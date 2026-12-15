#include "pin_geometry.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <map>
#include <numeric>
#include <set>
#include <vector>
using I=int32_t;
using L=int64_t;
using Clock=std::chrono::steady_clock;
#include "net_boxes.hpp"
#include "active_edges.hpp"
#ifdef _WIN32
#define TAIL_EXPORT __declspec(dllexport)
#else
#define TAIL_EXPORT
#endif
double elapsed(Clock::time_point start) { return std::chrono::duration<double>(Clock::now()-start).count(); }
#include "placement_search.hpp"
// Independent area-first layout. Each ID with no feasible placement keeps cid=-1.
extern "C" TAIL_EXPORT void propose_batch(
    const L *shape,const I *cell_index,const I *templates,const I *original,
    const I *preferred,const I *strips,const I *channels,const I *row_pg,
    const I *row_orientation,const I *flip_y,const double *weights,
    double maximum_rows,I *proposal) {
    Search board(shape,cell_index,templates,original,preferred,strips,channels,row_pg,
                 row_orientation,flip_y,weights,maximum_rows);
    const I n=board.n;
    auto height=[&](I i){return board.height(i);};
    auto width=[&](I i){return board.width(i);};
    std::vector<I> order(n);
    std::iota(order.begin(),order.end(),0);
    std::sort(order.begin(),order.end(),[&](I a,I b) {
        const I sa=width(a)*height(a),sb=width(b)*height(b);
        if (sa!=sb) return sa>sb;
        if (height(a)!=height(b)) return height(a)>height(b);
        return a<b;
    });
    // Only initial packing uses a coarser grid. All improvement and rehome
    // searches use the physical site pitch, including the first batch.
    struct Grid {I all=0,tall=0,left=INT32_MAX;};
    auto gcd=[](I a,I b){while (b) {I r=a%b;a=b;b=r;}return a;};
    std::map<I,Grid> grids;
    for (I k=0;k<shape[4];++k) {
        auto &g=grids[strips[3*k]];
        g.left=std::min(g.left,strips[3*k+1]);
    }
    for (I i:order) {
        auto &g=grids[cell_index[2*i+1]];
        g.all=gcd(g.all,width(i));
        if (height(i)>1) g.tall=gcd(g.tall,width(i));
    }
    L peak=0;
    auto place=[&](I i) {
        const auto &g=grids[cell_index[2*i+1]];
        const I unit=height(i)>1 ? g.tall:g.all;
        const double gx=double(original[2*i]-board.ox)/board.pitch;
        const I seed=g.left+unit*I(std::lround((gx-g.left)/unit));
        const auto p=board.nearest(i,INT64_MAX,seed);
        if (p.cid<0) return;
        board.install(p);
        peak=std::max(peak,board.dist(p));
    };
    auto visit=[&](I i) {
        if (board.pos[i].cid<0) return false;
        double best_gain=1e-5;
        return board.improve(i,peak,[&]() {
            double gain=0;
            for (auto p:board.plan)
                gain+=weights[height(p.id)]*(board.dist(board.pos[p.id])-board.dist(p));
            if (gain>best_gain) {best_gain=gain; board.best=board.plan;}
        });
    };
    const auto split=std::find_if(order.rbegin(),order.rend(),[&](I i){return height(i)>1;}).base();
    for (auto it=order.begin();it!=split;++it) place(*it);
    bool changed=false;
    for (auto it=split;it!=order.begin();) changed|=visit(*--it);
    if (changed) for (auto it=order.begin();it!=split;++it) visit(*it);
    for (auto it=split;it!=order.end();++it) place(*it);
    for (auto it=split;it!=order.end();++it) {
        const Change p=board.pos[*it];
        if (p.cid>=0 && 2*board.dist(p)>=board.rh) visit(*it);
    }
    for (const auto &p:board.pos) if (p.cid>=0) {
        proposal[3*p.id]=p.x;
        proposal[3*p.id+1]=p.y;
        proposal[3*p.id+2]=p.cid;
    }
}

extern "C" TAIL_EXPORT void repair_tail(
    const L *shape,const I *cell_index,const I *templates,const I *original,
    const I *placement,const I *strips,const I *channels,const I *row_pg,
    const I *row_orientation,const I *flip_y,const I *edge_types,const I *spacing,
    const L *pins,const L *fixed,const double *terminals,const L *sizes,
    const I *preferred,const double *weights,
    double maximum_rows,double edge_weight,double fraction,
    I *output,double *stats,const I *proposal) {
    // shape=[N,M,R,C,S,T,originX,originY,pitch,rowHeight].
    const I n=I(shape[0]),rows=I(shape[2]);
    const I edge_count=I(shape[5]);
    const L ox=shape[6],oy=shape[7],pitch=shape[8],row_height=shape[9];
    std::copy(placement,placement+4*n,output);
    Search board(shape,cell_index,templates,original,preferred,strips,channels,row_pg,
                 row_orientation,flip_y,weights,maximum_rows);
    auto master=[&](I i){return board.master(i);};
    auto width=[&](I i){return board.width(i);};
    auto height=[&](I i){return board.height(i);};
    auto distance=[&](I i,I x,I y){return board.distance(i,x,y);};
    auto orientation=[&](I i,I y){return board.orientation(i,y);};
    // Compare to A only after the slot exchange. Commit a whole region at a time.
    const auto merge_start=Clock::now();
    const double limit=maximum_rows*row_height;
    struct Region {
        double before=0, after=0;
        L peak=0;
        I over_count=0;
        L over_movement=0;
        bool valid=true, use=false;
    };
    std::map<I,Region> regions;
    std::vector<Region*> region(n);
    double sum_before=0;
    L reference_peak=0;
    for (I i=0;i<n;++i) {
        auto &reg=regions[cell_index[2*i+1]];
        region[i]=&reg;
        const L prior=distance(i,output[4*i],output[4*i+1]);
        const double weight=weights[height(i)];
        reference_peak=std::max(reference_peak,prior);
        sum_before+=weight*prior;
        reg.before+=weight*prior;
        if (proposal[3*i+2]<0) {
            reg.valid=false;
            ++stats[72];
            continue;
        }
        const L next=distance(i,proposal[3*i],proposal[3*i+1]);
        reg.after+=weight*next;
        reg.peak=std::max(reg.peak,next);
        // Compare both over-limit count and total movement in the same region.
        if (prior>limit) { --reg.over_count; reg.over_movement-=prior; }
        if (next>limit) { ++reg.over_count; reg.over_movement+=next; }
        stats[66]+=weight*next;
        stats[67]+=next>limit;
        stats[68]=std::max(stats[68],double(next));
        if (height(i)>1) stats[69]+=weight*(prior-next);
    }
    stats[65]=sum_before;
    for (auto &entry:regions) {
        auto &g=entry.second;
        g.use=g.valid && g.over_count<=0 && g.over_movement<=0 && g.after<g.before && (g.peak<=reference_peak ||
              (g.before-g.after)*(100*row_height+g.peak)>sum_before*(g.peak-reference_peak));
    }
    for (I i=0;i<n;++i) if (region[i]->use) {
        ++stats[70];
        std::copy_n(proposal+3*i,3,output+4*i);
    }
    stats[71]=elapsed(merge_start);
    std::vector<L> movement(n);
    std::vector<I> order(n);
    std::iota(order.begin(),order.end(),0);
    for (I cell=0;cell<n;++cell) {
        movement[cell]=distance(cell,output[4*cell],output[4*cell+1]);
        stats[5]+=movement[cell]; stats[7]=std::max(stats[7],double(movement[cell]));
        stats[10]+=movement[cell]>maximum_rows*row_height;
    }
    std::sort(order.begin(),order.end(),[&](I a,I b) { return movement[a]!=movement[b] ? movement[a]>movement[b]:a<b; });
    I selected=std::max<I>(1,I(std::ceil(n*fraction)));
    while (selected<n && movement[order[selected]]>maximum_rows*row_height) ++selected;
    auto started=Clock::now();

    std::vector<Change> initial;
    initial.reserve(n);
    double sum=0.,over=0.;
    std::map<L,I> histogram;
    for (I i=0;i<n;++i) {
        I x=output[4*i],y=output[4*i+1];
        initial.push_back({i,x,y,output[4*i+2]});

        sum+=movement[i]*weights[height(i)];
        if (movement[i]>limit) over+=movement[i];
        ++histogram[movement[i]];
    }
    // Net construction reads only the initial placement and immutable geometry.
    auto build_boxes=std::async(std::launch::async,[&] {
        NetBoxes boxes(n,terminals,sizes[2]);
        boxes.initialize([&](I i) {
            const auto &p = initial[i];
            return NetBoxes::Origin{orientation(i, p.y), ox + p.x * pitch, oy + p.y * row_height};
        });
        stats[16]=elapsed(started);
        return boxes;
    });
    auto pins_start=Clock::now();
    std::vector<std::vector<const L*>> master_pins(shape[1]);
    std::vector<RowObstacles> obstacles(rows);
    L margin=0;
    for (I k=0;k<sizes[0];++k) {
        const L *p=pins+8*k;
        master_pins[p[0]].push_back(p);
        margin=std::max({margin,std::abs(p[5]),std::abs(p[7])});
    }
    for (I k=0;k<sizes[1];++k) {
        const L *p=fixed+8*k;
        L lo=floor_div(p[3]-2*oy-8*row_height-margin,2*row_height)+1;
        L hi=floor_div(p[5]+margin-2*oy-1,2*row_height);
        for (L y=std::max<L>(lo,0);y<=std::min<L>(hi,rows-1);++y) obstacles[y].push_back(p);
    }
    std::vector<std::unordered_map<I,std::vector<Point>>> cache(rows);
    auto profile=[&](I i,I y)->const std::vector<Point>& {
        const I m=master(i);
        auto &store=cache[y];
        auto it=store.find(m);
        if (it!=store.end()) return it->second;
        Cell c{0,y,m,width(i),height(i),orientation(i,y),0,0,0,0,0};
        return store.emplace(m,risk_profile(c,c.orientation,2*ox,2*oy+2*y*row_height,2*pitch,2*row_height,
                                             master_pins[m],obstacles[y])).first->second;
    };
    auto risk=[&](I i,I x,I y) {return risk_at(profile(i,y),x);};
    std::vector<I> pin_count(n);
    {
        // Each worker builds complete profiles for its assigned rows.
        std::vector<std::vector<I>> starts(rows);
        for (I i=0;i<n;++i) starts[output[4*i+1]].push_back(i);
        std::atomic<I> next_row{0};
        auto fill=[&]() {
            for (I y=next_row++;y<rows;y=next_row++)
                for (I i:starts[y]) pin_count[i]=risk(i,output[4*i],y);
        };
        std::vector<std::thread> workers;
        for (I j=1;j<std::min<I>(7,rows);++j) workers.emplace_back(fill);
        fill();
        for (auto &worker:workers) worker.join();
    }
    I bad=std::accumulate(pin_count.begin(),pin_count.end(),I(0));
    stats[18]=bad;
    stats[17]=elapsed(pins_start);
    auto nets=build_boxes.get();
    stats[20]=nets.gp; stats[21]=nets.length;
    // Selection changes across sweeps. All selected cells go through improve().
    const I tail=selected;
    for (I j=tail;j<n;++j) {
        const I i=order[j];
        if (pin_count[i]) ++stats[26];
        if (pin_count[i] || height(i)>1) order[selected++]=i;
    }
    order.resize(selected);
    stats[0]=selected;
    started=Clock::now();
    for (auto p:initial) board.install(p);
    const bool active=active_spacing(n,edge_types,edge_count,spacing);
    using Pair=std::pair<I,I>;
    std::map<Pair,I> violations;
    auto side=[&](I i,bool right) {
        return edge_types[2*i+I(right!=(orientation(i,board.pos[i].y)>=2))];
    };
    // A pair can touch on multiple rows. Keep its row multiplicity but charge
    // only one violation. Changes to a link affect just its two endpoints.
    auto link=[&](I a,I b,I delta) {
        if (a<0 || b<0) return;
        const I gap=board.pos[b].x-board.pos[a].x-width(a);
        if (gap>=spacing[side(a,true)*edge_count+side(b,false)]) return;
        const Pair key{a,b};
        if (!(violations[key]+=delta)) violations.erase(key);
    };
    if (active) for (const auto &line:board.occupied) {
        I prior=-1;
        for (auto p:line) {link(prior,p.second,1);prior=p.second;}
    }
    auto edit=[&](Change p,bool add) {
        if (!add) board.mark(p,false);
        else board.pos[p.id]=p;
        for (I y=p.y;y<p.y+height(p.id);++y) {
            const auto &line=board.occupied[y];
            auto it=line.lower_bound({p.x,-1});
            const I a=it==line.begin()?-1:std::prev(it)->second;
            const I b=it==line.end()?-1:it->second;
            const I sign=add?1:-1;
            link(a,b,-sign);link(a,p.id,sign);link(p.id,b,sign);
        }
        if (add) board.mark(p,true);
    };
    auto edge_count_after=[&]() {
        board.undo.clear();
        for (auto p:board.plan) {
            board.undo.push_back(board.pos[p.id]);
            edit(board.pos[p.id],false);
        }
        for (auto p:board.plan) edit(p,true);
        const I count=I(violations.size());
        for (auto p:board.plan) edit(p,false);
        for (auto p:board.undo) edit(p,true);
        return count;
    };
    stats[27]=violations.size();
    stats[13]=elapsed(started);
    started=Clock::now();
    auto price=[&](double disp,double excess,L peak,I count,double wire) {
        const double mm=1+double(peak)/(100*row_height)*std::max(1.,excess/limit);
        const double dh=nets.gp ? std::max(0.,wire/nets.gp-1.) : 0.;
        return disp*mm*(1+dh+std::min(.2,double(count)/n));
    };
    auto current_price=[&]() {
        return price(sum,over,histogram.rbegin()->first,bad+I(violations.size()),nets.length);
    };
    auto visit=[&](I i) {
        const L peak=histogram.rbegin()->first;
        double best_price=current_price();
        // The free-interval index is rolled back after each candidate. Only
        // the winning plan is committed to positions and net bounding boxes.
        auto score=[&]() {
            double delta=0.,excess=0.;
            I pins_delta=0;
            for (auto p:board.plan) {
                const L d=board.dist(p);
                delta+=weights[height(p.id)]*(d-movement[p.id]);
                excess+=(d>limit?d:0)-(movement[p.id]>limit?movement[p.id]:0);
                pins_delta+=risk(p.id,p.x,p.y)-pin_count[p.id];
            }
            const I count=bad+pins_delta+(active?edge_count_after():0);
            if (nets.gp) {
                double max_drop=0;
                for (auto p:board.plan) {
                    const auto prev=board.pos[p.id];
                    if (orientation(p.id,p.y)!=orientation(p.id,prev.y)) {
                        max_drop=nets.length;
                        break;
                    }
                    const L travel=std::abs(p.x-prev.x)*pitch+std::abs(p.y-prev.y)*row_height;
                    max_drop+=double(travel+2)*nets.degree(p.id);
                }
                if (price(sum+delta,over+excess,peak,count,nets.length-max_drop)>=best_price) {
                    ++stats[60];
                    return;
                }
            }
            for (auto p:board.plan)
                nets.stage(p.id,orientation(p.id,p.y),ox+p.x*pitch,oy+p.y*row_height);
            const double wire=nets.length+nets.finish(board.plan,false);
            ++stats[23];
            const double q=price(sum+delta,over+excess,peak,count,wire);
            if (q<best_price-1e-7) {best_price=q;board.best=board.plan;}
        };
        if (!board.improve(i,peak,score)) return;
        if (active) {
            // Reconstruct the old adjacency only for the small changed set.
            for (auto p:board.best) board.mark(p,false);
            for (auto p:board.best) {
                const I j=p.id;
                board.pos[j]={j,output[4*j],output[4*j+1],output[4*j+2]};
                board.mark(board.pos[j],true);
            }
            for (auto p:board.best) edit(board.pos[p.id],false);
            for (auto p:board.best) edit(p,true);
        }
        stats[9]+=board.pos[i].y!=output[4*i+1];
        stats[25]+=board.best.size()-1;
        for (auto p:board.best) {
            const I j=p.id;
            const L d=board.dist(p);
            if (--histogram[movement[j]]==0) histogram.erase(movement[j]);
            ++histogram[d];
            sum+=weights[height(j)]*(d-movement[j]);
            over+=(d>limit?d:0)-(movement[j]>limit?movement[j]:0);
            movement[j]=d;
            bad-=pin_count[j];
            pin_count[j]=risk(j,p.x,p.y);
            bad+=pin_count[j];
            output[4*j]=p.x;output[4*j+1]=p.y;output[4*j+2]=p.cid;
            nets.stage(j,orientation(j,p.y),ox+p.x*pitch,oy+p.y*row_height);
        }
        nets.finish(board.best,true);
    };
    for (I i:order) visit(i);
    std::reverse(order.begin(),order.end());
    for (I pass=0;pass<2;++pass) {
        const auto begin=Clock::now();
        const L before=board.accepted;
        const double cost=current_price();
        for (I i:order) if (height(i)>1) {visit(i);++stats[34];}
        const L accepted=board.accepted-before;
        stats[35]+=accepted;
        stats[36+3*pass]=accepted;
        stats[37+3*pass]=elapsed(begin);
        stats[38+3*pass]=cost-current_price();
        if (!accepted) break;
        std::reverse(order.begin(),order.end());
    }
    const auto pin_start=Clock::now();
    const I pins_before=bad;
    const L before=board.accepted;
    for (I i:order) if (height(i)==1 && pin_count[i]) {++stats[61];visit(i);}
    stats[62]=board.accepted-before;
    stats[63]=pins_before-bad;
    stats[64]=elapsed(pin_start);
    stats[2]=board.visits;stats[3]=board.gaps;stats[4]=board.accepted;
    stats[24]=board.joint;stats[29]=board.attempts;stats[30]=board.complete;
    stats[19]=bad;stats[22]=nets.length;stats[28]=violations.size();
    stats[14]=elapsed(started);
    for (L d:movement) {
        stats[6]+=d;stats[8]=std::max(stats[8],double(d));stats[11]+=d>limit;
    }
}
