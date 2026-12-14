#include "pin_geometry.hpp"
#include <numeric>
#include <chrono>
using I=int32_t;
#include "net_boxes.hpp"
#include "active_edges.hpp"

// Distances are in DBU. Cap and load store row slices in horizontal DBU.
struct Bin {
    double cap=0,load=0,change=0;
    bool touched=false;
};
EXPORT void row_refine(const L *shape,const I *index,const I *tmpl,const I *gp,I *out,
             const I *ch,const I *pg,const I *ro,const I *sym,const I *edges,const I *spacing,
             const L *pins,const L *fixed,const double *term,const double *cfg,double *report) {
    using Clock=std::chrono::steady_clock;
    const auto start=Clock::now();
    const I n=shape[0],masters=shape[1],rows=shape[2],nc=shape[3],nt=shape[4];
    const L ox=shape[5],oy=shape[6],pt=shape[7],rh=shape[8];
    const L limit=std::llround(cfg[0]*rh);
    const double util=cfg[1],pin_cost=cfg[2]*rh,edge_cost=cfg[3]*rh,wire=cfg[4],density=cfg[5];
    const I passes=cfg[6],radius=cfg[7],max_push=cfg[8];
    std::vector<Change> pos(n);
    auto master=[&](I i){return index[2*i];};
    auto width=[&](I i){return tmpl[3*master(i)];};
    auto height=[&](I i){return tmpl[3*master(i)+1];};
    auto domain=[&](I i){return index[2*i+1];};
    auto orient=[&](I i,I y){
        if(height(i)==1)return ro[y];
        return height(i)%2 && pg[y]!=tmpl[3*master(i)+2]?1:0;
    };
    auto dist=[&](I i,I x,I y)->L{
        return std::abs(ox+x*pt-gp[2*i])+std::abs(oy+y*rh-gp[2*i+1]);
    };
    auto gx=[&](I i){return I(std::lround(double(gp[2*i]-ox)/pt));};
    std::vector<std::vector<const L*>> rects(masters),obs(rows);
    L margin=0;
    for(I k=0;k<shape[9];k++){
        const L *p=pins+8*k;
        rects[p[0]].push_back(p);
        margin=std::max({margin,std::abs(p[5]),std::abs(p[7])});
    }
    for(I k=0;k<shape[10];k++){
        const L *p=fixed+8*k;
        const L lo=floor_div(p[3]-2*oy-8*rh-margin,2*rh)+1, hi=floor_div(p[5]+margin-2*oy-1,2*rh);
        for(L y=std::max<L>(lo,0);y<=std::min<L>(rows-1,hi);y++) obs[y].push_back(p);
    }
    I cols=0;
    std::vector<std::vector<I>> options(rows);
    for(I id=0;id<nc;id++)if(ch[9*id+1]==1){
        options[ch[9*id]].push_back(id);
        cols=std::max(cols,ch[9*id+4]);
    }
    std::vector<std::map<I,std::vector<Point>>> cache(rows);
    // A compact row/master table removes binary searches from the inner loop.
    // Very large libraries keep the interval representation.
    const bool dense=double(rows)*masters*cols < 64000000;
    std::vector<std::vector<I>> cost_at(dense?size_t(rows)*masters:0);
    auto risk=[&](I i,I x,I y){
        if(obs[y].empty())return 0;
        const I m=master(i);
        auto table=dense?&cost_at[size_t(y)*masters+m]:nullptr;
        if(table && !table->empty())return (*table)[x];
        auto &map=cache[y];
        auto at=map.find(m);
        if(at==map.end()){
            Cell c{0,y,m,width(i),height(i),orient(i,y),0,0,0,0,0};
            at=map.emplace(m,risk_profile(c,c.orientation,2*ox,2*(oy+y*rh),2*pt,2*rh,rects[m],obs[y])).first;
        }
        if(!table)return risk_at(at->second,x);
        table->resize(cols);
        I u=0,price=0;
        for(auto point:at->second){
            const I v=I(std::min<L>(cols,std::max<L>(point.first,0)));
            std::fill(table->begin()+u,table->begin()+v,price);
            price=point.second;u=v;
        }
        std::fill(table->begin()+u,table->end(),price);
        return (*table)[x];
    };
    const I max_gap=active_spacing(n,edges,nt,spacing)?*std::max_element(spacing,spacing+nt*nt):0;
    std::vector<I> board(size_t(cols)*rows,-1);
    auto at=[&](I x,I y){return x<0||x>=cols?-1:board[size_t(y)*cols+x];};
    auto paint=[&](Change p,I id){
        for(I y=p.y;y<p.y+height(p.id);y++)
            std::fill_n(board.data()+size_t(y)*cols+p.x,width(p.id),id);
    };
    const L side=8*rh;
    const I nx=(cols*pt+side-1)/side,ny=(rows+7)/8;
    std::map<I,I> group;
    for(I id=0;id<nc;id++)if(!group.count(ch[id*9+2])){
        const I number=group.size();
        group[ch[id*9+2]]=number;
    }
    std::vector<I> region(n);
    std::vector<Bin> bins(nx*ny*group.size());
    std::vector<double> area(group.size()),cap(group.size());
    std::vector<Bin*> dirty;
    auto slices=[&bins,pt,side,nx,ny](I group,I x,I y,I w,auto fn){
        const L end=(x+w)*pt;
        for(L l=x*pt;l<end;){
            L r=std::min(end,(l/side+1)*side);
            fn(bins[(group*ny+y/8)*nx+l/side],r-l);
            l=r;
        }
    };
    double total_area=0;
    for(I id=0;id<nc;id++)if(ch[9*id+1]==1){
        const I *c=ch+9*id;
        I g=group.at(c[2]);
        slices(g,c[3],c[0],c[4]-c[3],[&](Bin &b,L amount){b.cap+=amount;cap[g]+=amount;});
    }
    L peak=0;
    double sum_d=0;
    std::vector<L> d(n);
    std::vector<I> bad(n);
    I violations=0;
    NetBoxes nets(n,term,shape[11]);
    auto stage=[&](Change p){nets.stage(p.id,orient(p.id,p.y),ox+p.x*pt,oy+p.y*rh);};
    for(I i=0;i<n;i++){
        pos[i]={i,out[4*i],out[4*i+1],out[4*i+2]};
        auto p=pos[i];
        paint(p,i);
        stage(p);
        d[i]=dist(i,p.x,p.y);
        peak=std::max(peak,d[i]);
        sum_d+=d[i];
        region[i]=group.at(domain(i));
        for(I y=p.y;y<p.y+height(i);y++)slices(region[i],p.x,y,width(i),[&](Bin &b,L amount){
            b.load+=amount; area[region[i]]+=amount;total_area+=amount;
        });
    }
    nets.finish(pos,true);
    for(size_t g=0;g<area.size();g++){
        const double target=std::max(util,area[g]/std::max(1.,cap[g]));
        for(I k=0;k<nx*ny;++k)bins[g*nx*ny+k].cap*=target;
    }
    auto overflow=[&](){
        double sum=0;
        for(auto &b:bins)sum+=std::max(0.,b.load-b.cap);
        return sum/total_area;
    };
    std::vector<std::vector<I>> ids(rows);
    for(I i=0;i<n;i++)ids[pos[i].y].push_back(i);
    std::atomic<I> next{0};
    auto seed=[&](){
        for(I y=next++;y<rows;y=next++)for(I i:ids[y])bad[i]=risk(i,pos[i].x,y);
    };
    std::vector<std::thread> workers;
    for(I j=1;j<8;j++)workers.emplace_back(seed);
    seed();
    for(auto &t:workers)t.join();
    violations=std::accumulate(bad.begin(),bad.end(),0);
    report[0]=violations;report[2]=sum_d/(n*rh);report[4]=100*overflow();
    report[6]=nets.gp?100*(nets.length/nets.gp-1):0;
    report[14]=std::chrono::duration<double>(Clock::now()-start).count();
    const double pressure=density*rh*n*1./total_area;
    auto charge=[&](Change p,int sign){
        slices(region[p.id],p.x,p.y,width(p.id),[&](Bin &b,L amount){
            if(!b.touched){b.touched=true;dirty.push_back(&b);}
            b.change+=sign*amount;
        });
    };
    auto settle=[&](bool commit){
        double delta=0;
        for(auto b:dirty){
            delta+=std::max(0.,b->load+b->change-b->cap)-std::max(0.,b->load-b->cap);
            if(commit)b->load+=b->change;
            b->change=0;b->touched=false;
        }
        dirty.clear();
        return delta;
    };
    std::vector<unsigned char> touched(n);
    std::vector<Change> moves,best;
    moves.reserve(48);best.reserve(48);
    auto side_type=[&](I i,I y,bool right){return edges[2*i+int(right!=(orient(i,y)>=2))];};
    auto count_edges=[&](bool after){
        I count=0;
        for(auto v:moves){
            const Change p=after?v:pos[v.id];
            for(I k=0;k<max_gap;k++){
                const I j=at(p.x-k-1,p.y);
                if(j<0)continue;
                count+=k<spacing[side_type(j,height(j)==1?p.y:pos[j].y,true)*nt+side_type(p.id,p.y,false)];
                break;
            }
            for(I k=0;k<max_gap;k++){
                const I j=at(p.x+width(p.id)+k,p.y);
                if(j<0)continue;
                if(!touched[j]) count+=k<spacing[side_type(p.id,p.y,true)*nt+side_type(j,pos[j].y,false)];
                break;
            }
        }
        return count;
    };
    double best_cost=0;
    auto evaluate=[&](bool commit){
        double delta=0;
        I pins_delta=0;
        for(auto p:moves){
            const I i=p.id;
            L value=dist(i,p.x,p.y);
            if(value>peak || (value>limit && value>d[i]))return;
            delta+=value-d[i];
            pins_delta+=risk(i,p.x,p.y)-bad[i];
        }
        double cost=delta+pin_cost*pins_delta;
        if(util<1){
            for(auto p:moves){
                const Change old=pos[p.id];
                // Same bin and same domain: the moved width cancels exactly.
                if(p.y/8==old.y/8 && std::min(old.x,p.x)*pt/side==
                   ((std::max(old.x,p.x)+width(p.id))*pt-1)/side)continue;
                charge(old,-1);charge(p,1);
            }
            cost+=pressure*settle(commit);
        }
        if(!commit && cost>=best_cost && !max_gap)return;
        I edge_delta=0;
        if(max_gap || commit){
            for(auto p:moves)touched[p.id]=1;
            if(max_gap)edge_delta-=count_edges(false);
            if(!commit && cost+edge_cost*edge_delta>=best_cost){
                for(auto p:moves)touched[p.id]=0;
                return;
            }
            for(auto p:moves)paint(pos[p.id],-1);
            for(auto p:moves)paint(p,p.id);
            if(max_gap)edge_delta+=count_edges(true);
            if(!commit){
                for(auto p:moves)paint(p,-1);
                for(auto p:moves)paint(pos[p.id],p.id);
            }
            for(auto p:moves)touched[p.id]=0;
            cost+=edge_cost*edge_delta;
        }
        if(!commit && cost>=best_cost)return;
        for(auto p:moves)stage(p);
        cost+=wire*nets.finish(moves,commit);
        if(!commit){
            if(cost<best_cost-1e-5){best=moves;best_cost=cost;}
            return;
        }
        report[8]+=edge_delta;
        violations+=pins_delta;
        sum_d+=delta;
        for(auto p:moves){
            const I i=p.id;
            pos[i]=p;
            d[i]=dist(i,p.x,p.y);
            bad[i]=risk(i,p.x,p.y);
        }
    };
    // Insert at x and shift each overlapping neighbor just far enough.
    // A cut at the old cell boundary also supports different-width exchanges.
    auto insert=[&](I i,I x,I cid,I removed,I cut){
        const I *c=ch+9*cid;
        const I y=c[0],end=x+width(i);
        if(x<c[3] || end>c[4])return false;
        moves.push_back({i,x,y,cid});
        I wall=x;
        for(I k=cut-1;k>=wall;){
            I j=at(k,y);
            if(j<0 || j==removed){--k;continue;}
            if(height(j)!=1 || moves.size()>size_t(max_push))return false;
            auto p=pos[j];
            wall-=width(j);
            if(wall<ch[9*p.cid+3])return false;
            moves.push_back({j,wall,y,p.cid});
            k=p.x-1;
        }
        wall=end;
        for(I k=cut;k<wall;){
            I j=at(k,y);
            if(j<0 || j==removed){++k;continue;}
            if(height(j)!=1 || moves.size()>size_t(max_push))return false;
            auto p=pos[j];
            if(wall+width(j)>ch[9*p.cid+4])return false;
            moves.push_back({j,wall,y,p.cid});
            k=p.x+width(j);
            wall+=width(j);
        }
        return true;
    };
    auto bound=[&](I x,I lo,I hi){return std::max(lo,std::min(x,hi));};
    // When a cell leaves a row, the cells abutting that vacancy can
    // approach their own targets. Compute this source gain once per cell.
    std::vector<Change> relief;
    auto reclaim=[&](I i){
        relief.clear();
        const auto a=pos[i];
        I free=width(i);
        double gain=0;
        for(I sign:{-1,1}){
            I cursor=sign<0?a.x-1:a.x+width(i),slack=free;
            for(I k=0;k<6 && slack>0;k++){
                I j=at(cursor,a.y);
                if(j<0 || height(j)>1 || pos[j].cid!=a.cid)break;
                const auto p=pos[j];
                I shift=std::min(slack,sign*(p.x-gx(j)));
                if(shift<=0)break;
                I x=p.x-sign*shift;
                if(risk(j,x,p.y)>bad[j])break;
                gain+=d[j]-dist(j,x,p.y);
                relief.push_back({j,x,p.y,p.cid});
                if(k==0)free-=shift;
                slack=shift;
                cursor+=width(j)*sign;
            }
        }
        return L(gain);
    };
    auto consider=[&](){
        if(moves[0].y!=pos[moves[0].id].y) moves.insert(moves.end(),relief.begin(),relief.end());
        evaluate(false);
    };
    auto trial_insert=[&](I i,I x,I cid){
        const I y=ch[9*cid],w=width(i),remove=y==pos[i].y?i:-1;
        I cut=x+w/2;
        const I j=at(cut,y);
        if(j>=0 && j!=remove){
            const I u=pos[j].x,v=u+width(j);
            cut=u+v>=x+x+w?u:v;
            moves.clear();
            const bool fits=insert(i,x,cid,remove,cut);
            if(fits)consider();
            if(!fits || (u<=x && v>=x+w)){
                moves.clear();
                if(insert(i,x,cid,remove,cut==u?v:u))consider();
            }
        }else{
            moves.clear();
            if(insert(i,x,cid,remove,cut))consider();
        }
    };
    auto exchange=[&](I i,I j){
        const Change a=pos[i],b=pos[j];
        if(height(j)!=1 || domain(i)!=domain(j) || (ro[a.y]&1 && !(sym[master(j)]&4)))return;
        I x=bound(gx(i),b.x+std::min(0,width(j)-width(i)),b.x+std::max(0,width(j)-width(i)));
        I u=bound(gx(j),a.x+std::min(0,width(i)-width(j)),a.x+std::max(0,width(i)-width(j)));
        if(dist(i,x,b.y)+dist(j,u,a.y)>d[i]+d[j]+pin_cost*(bad[i]+bad[j])+2*rh)return;
        moves.clear();
        if(insert(i,x,b.cid,j,b.x) && insert(j,u,a.cid,i,a.x))evaluate(false);
    };
    // A cut at the boundary of a neighboring cell preserves its side.
    // Test both gap endpoints as well as the location nearest the GP.
    auto boundaries=[&](I i,I cid,I lo,I hi){
        const I y=ch[9*cid],w=width(i),remove=y==pos[i].y?i:-1;
        for(I k=std::max(0,lo);k<hi;){
            const I j=at(k,y);
            if(j<0){++k;continue;}
            I l=pos[j].x,r=l+width(j);
            k=r;
            if(j==remove)continue;
            for(I u:{l-w,r}){
                if(u<lo || u+w>hi || (y==pos[i].y && u==pos[i].x))continue;
                if(dist(i,u,y)>d[i]+bad[i]*pin_cost+pt+(y!=pos[i].y?rh/2:0))continue;
                moves.clear();
                if(insert(i,u,cid,remove,u==r?r:l))consider();
            }
        }
    };
    auto compact=[&](I i,int sign,bool spread){
        const auto a=pos[i];
        I w=width(i),to=gx(i);
        const I delta=sign*(to-a.x);
        I steps=delta;
        if(spread){
            const L boundary=(a.x*pt+w*pt/2+side/2)/side*side;
            steps=sign>0 ? I((boundary+pt-1)/pt)-a.x : a.x+w-I(boundary/pt);
        }
        if(steps<=0)return;
        I stop=std::min(steps,I(2*rh/pt));
        I last=a.x+((sign>0)?w:-1),gap=0;
        for(I k=0;k<max_push && gap<stop;k++){
            const I j=at(last,a.y);
            if(j<0){last+=sign;++gap;continue;}
            if(height(j)>1 || ch[9*pos[j].cid+2]!=domain(i))break;
            last+=sign*width(j);
        }
        gap=std::min(gap,sign>0?ch[9*a.cid+4]-a.x-w:a.x-ch[9*a.cid+3]);
        if(!gap)return;
        for(I step:{gap,1}){
            moves.clear();
            if(insert(i,a.x+step*sign,a.cid,i,a.x))evaluate(false);
            if(gap==1)break;
        }
    };
    std::vector<I> order;
    for(auto &line:ids){
        std::sort(line.begin(),line.end(),[&](I a,I b){return pos[a].x<pos[b].x;});
        for(I i:line)if(height(i)==1)order.push_back(i);
    }
    for(I pass=0;pass<passes;pass++){
        I accepted=0;
        for(I i:order){
            const auto a=pos[i];
            const I w=width(i),px=gx(i);
            best.clear();best_cost=-1e-5;
            const I range=I(rh/pt);
            if(px!=a.x){
                compact(i,px>a.x?1:-1,false);
                if(std::abs(px-a.x)<=radius*rh/pt)trial_insert(i,bound(px,ch[9*a.cid+3],ch[9*a.cid+4]-w),a.cid);
            }
            if(util<1 && ((a.x*pt+side/2)%side > side/2-rh-w*pt && (a.x*pt+side/2)%side < side/2+rh)){
                compact(i,1,true);compact(i,-1,true);
            }
            if(bad[i] || std::abs(px-a.x)*pt>rh/2){
                const I rad=range*(bad[i]?2:1);
                boundaries(i,a.cid,px-rad,px+w+rad);
            }
            bool congested=false;
            if(util<1 && (a.y%8==0 || a.y%8==7)){
                slices(region[i],a.x,a.y,w,[&](Bin &b,L){congested|=b.load>b.cap;});
            }
            const L freed=reclaim(i);
            if(!bad[i] && (d[i]+freed)*2<rh && !congested){
                if(!best.empty()){moves=best;evaluate(true);++accepted;}
                continue;
            }
            const I center=I(std::lround(double(gp[2*i+1]-oy)/rh));
            const L reach=std::min<L>(radius*rh,d[i]+freed+L(bad[i]*pin_cost)+(congested?rh:0));
            for(I y=std::max(0,center-radius);y<=std::min(rows-1,center+radius);y++){
                if(y==a.y || std::abs(oy+y*rh-gp[2*i+1])>reach)continue;
                if((ro[y]&1) && !(sym[master(i)]&4))continue;
                for(I cid:options[y]){
                    const I *c=ch+9*cid;
                    if(c[2]!=domain(i) || c[4]-c[3]<w)continue;
                    const I x=bound(px,c[3],c[4]-w);
                    if(dist(i,x,y)>reach+pt)continue;
                    if(std::abs(oy+y*rh-gp[2*i+1])>d[i]+freed+bad[i]*pin_cost && y/8==a.y/8)continue;
                    trial_insert(i,x,cid);
                    if(bad[i] || dist(i,x,y)+rh/4<d[i])boundaries(i,cid,x-range,x+w+range);
                    const I lo=std::max(c[3],x-I(rh/pt)),hi=std::min(c[4],x+w+I(rh/pt));
                    for(I k=lo;k<hi;){
                        I j=at(k,y);
                        if(j<0){++k;continue;}
                        exchange(i,j);
                        k=pos[j].x+width(j);
                    }
                }
            }
            if(!best.empty()){
                moves=best;
                report[9]+=moves.size();
                report[10]+=bad[i]>0;
                report[11]+=best[0].y!=a.y;
                evaluate(true);++accepted;
            }
        }
        if(pass<12)report[15+pass]=accepted;
        if(!accepted)break;
        std::reverse(order.begin(),order.end());
    }
    report[1]=violations;report[3]=sum_d/(n*rh);report[5]=100*overflow();
    report[7]=nets.gp?100*(nets.length/nets.gp-1):0;
    report[12]=*std::max_element(d.begin(),d.end())/double(rh);
    report[13]=std::count_if(d.begin(),d.end(),[&](L distance){return distance>limit;});
    for(auto p:pos){
        I *v=out+4*p.id;
        if(v[2]!=p.cid)v[3]=-1;
        v[0]=p.x;v[1]=p.y;v[2]=p.cid;
    }
}
