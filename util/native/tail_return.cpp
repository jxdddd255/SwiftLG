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
// 与std::clamp等价，兼容远端GCC5的C++14标准库。
I clamp_site(I value,I lower,I upper) { return std::min(std::max(value,lower),upper); }
#ifdef _WIN32
#define TAIL_EXPORT __declspec(dllexport)
#else
#define TAIL_EXPORT
#endif
double elapsed(Clock::time_point start) { return std::chrono::duration<double>(Clock::now()-start).count(); }
const I NO_LEFT=std::numeric_limits<I>::min(),NO_RIGHT=std::numeric_limits<I>::max();
struct EmptyIntervals {
    std::vector<std::map<I,I>> spans;
    EmptyIntervals(const I *strips,I count):spans(count) {
        for (I resource=0;resource<count;++resource) spans[resource][strips[3*resource+1]]=strips[3*resource+2];
    }
    void occupy(const I *channel,I x,I width) {
        for (I k=0;k<channel[1];++k) {
            auto &line=spans[channel[5+k]];
            auto at=std::prev(line.upper_bound(x));
            I left=at->first,right=at->second;
            line.erase(at);
            if (left<x) line[left]=x;
            if (x+width<right) line[x+width]=right;
        }
    }
    void release(const I *channel,I x,I width) {
        for (I k=0;k<channel[1];++k) {
            auto &line=spans[channel[5+k]];
            auto next=line.lower_bound(x);
            I left=x,right=x+width;
            if (next!=line.begin()) {
                auto previous=std::prev(next);
                if (previous->second==x) { left=previous->first; line.erase(previous); }
            }
            if (next!=line.end() && next->first==right) { right=next->second; line.erase(next); }
            line[left]=right;
        }
    }
    I nearest(const I *channel,I width,I x,bool search_right) const {
        while (channel[3]<=x && x<=channel[4]-width) {
            I previous=x;
            for (I k=0;k<channel[1];++k) {
                const auto &line=spans[channel[5+k]];
                auto at=line.upper_bound(x);
                if (search_right) {
                    if (at!=line.begin() && std::prev(at)->second>=x+width) continue;
                    while (at!=line.end() && at->second-at->first<width) ++at;
                    if (at==line.end()) return NO_RIGHT;
                    x=at->first;
                } else {
                    if (at==line.begin()) return NO_LEFT;
                    --at;
                    while (at->second-at->first<width) {
                        if (at==line.begin()) return NO_LEFT;
                        --at;
                    }
                    x=std::min(x,at->second-width);
                }
            }
            if (x==previous) return x;
        }
        return search_right ? NO_RIGHT:NO_LEFT;
    }
    std::pair<I,I> window(const I *channel,I width,I x) const {
        I left=channel[3],right=channel[4]-width;
        for (I k=0;k<channel[1];++k) {
            const auto &line=spans[channel[5+k]];
            auto at=std::prev(line.upper_bound(x));
            left=std::max(left,at->first); right=std::min(right,at->second-width);
        }
        return {left,right};
    }
};
extern "C" TAIL_EXPORT void repair_tail(
    const L *shape,const I *cell_index,const I *templates,const I *original,
    const I *placement,const I *strips,const I *channels,const I *row_pg,
    const I *row_orientation,const I *flip_y,const I *edge_types,const I *spacing,
    const L *pins,const L *fixed,const double *terminals,const L *sizes,
    const I *near_ids,const double *weights,
    double maximum_rows,double edge_weight,double fraction,
    I *output,double *stats) {
    // shape=[N,M,R,C,S,T,originX,originY,pitch,rowHeight].
    const I n=I(shape[0]),rows=I(shape[2]),channel_count=I(shape[3]),resources=I(shape[4]);
    const I edge_count=I(shape[5]);
    const L ox=shape[6],oy=shape[7],pitch=shape[8],row_height=shape[9];
    std::copy(placement,placement+4*n,output);
    auto master=[&](I cell) { return cell_index[2*cell]; };
    auto width=[&](I cell) { return templates[3*master(cell)]; };
    auto height=[&](I cell) { return templates[3*master(cell)+1]; };
    auto distance=[&](I cell,I x,I row) {
        return std::llabs(ox+L(x)*pitch-original[2*cell])+std::llabs(oy+L(row)*row_height-original[2*cell+1]);
    };
    auto orientation=[&](I cell,I row) {
        if (height(cell)==1) return row_orientation[row];
        return height(cell)%2 && row_pg[row]!=templates[3*master(cell)+2] ? 1:0;
    };
    std::vector<std::vector<I>> by_row(rows);
    for (I id=0;id<channel_count;++id) by_row[channels[9*id]].push_back(id);
    // Try reserving continuous multi-row footprints before refilling the gaps.
    // The legal seed is retained unless the complete replay improves displacement.
    const auto pack_start=Clock::now();
    const double limit=maximum_rows*row_height;
    struct Lattice {
        I unit=0, tall=0;
        I start=INT32_MAX;
        L peak=0, new_peak=0;
        double cost=0, proposed=0;
        bool valid=true;
    };
    auto gcd=[](I a,I b) { while (b) { const I r=a%b; a=b; b=r; } return a; };
    std::map<I,Lattice> regions;
    for (I r=0;r<resources;++r) {
        auto &reg=regions[strips[3*r]];
        reg.start=std::min(reg.start,strips[3*r+1]);
    }
    std::vector<Lattice*> lattice(n);
    for (I i=0;i<n;++i) {
        auto &reg=regions[cell_index[2*i+1]];
        reg.unit=gcd(reg.unit,width(i));
        if (height(i)>1) reg.tall=gcd(reg.tall,width(i));
        lattice[i]=&reg;
    }
    std::vector<I> priority;
    EmptyIntervals free_sites(strips,resources);
    std::vector<Change> pack;
    pack.reserve(n+5);
    double saved=0.;
    L peak=0;
    for (I i=0;i<n;++i) {
        const L d=distance(i,output[4*i],output[4*i+1]);
        peak=std::max(peak,d);
        auto &reg=*lattice[i]; reg.peak=std::max(reg.peak,d);
        if (d>limit) {
            free_sites.occupy(channels+9*output[4*i+2],output[4*i],width(i));
        } else {
            priority.push_back(i);
            saved+=weights[height(i)]*d; reg.cost+=weights[height(i)]*d;
        }
    }
    stats[65]=saved;
    std::sort(priority.begin(),priority.end(),[&](I a,I b) {
        const I sa=width(a)*height(a),sb=width(b)*height(b);
        if (sa!=sb) return sa>sb;
        if (height(a)!=height(b)) return height(a)>height(b);
        if (width(a)!=width(b)) return width(a)>width(b);
        return a<b;
    });
    auto reserve=[&](I i,I unit,Change *previous,bool trial=false) {
        const I w=width(i),h=height(i);
        auto &reg=*lattice[i];
        const I cx=reg.start+unit*I(std::lround((double(original[2*i]-ox)/pitch-reg.start)/unit));
        const I cy=clamp_site(I(std::lround(double(original[2*i+1]-oy)/row_height)),0,rows-1);
        I id=-1,site=0;
        L best=std::numeric_limits<L>::max();
        auto offer=[&](I cid) {
            if (cid<0) return;
            const I *c=channels+9*cid;
            if (c[1]!=h || c[2]!=cell_index[2*i+1] || c[4]-c[3]<w) return;
            if ((orientation(i,c[0])&1) && !flip_y[master(i)]) return;
            if (!(h%2) && row_pg[c[0]]!=templates[3*master(i)+2]) return;
            const I pos=clamp_site(cx,c[3],c[4]-w);
            if (distance(i,pos,c[0])>=best) return;
            for (bool right:{false,true}) {
                const I x=free_sites.nearest(c,w,pos,right);
                if (x==NO_LEFT || x==NO_RIGHT) continue;
                const L d=distance(i,x,c[0]);
                if (d<best) {best=d;id=cid;site=x;}
                if (x==pos) break;
            }
        };
        if (previous) {
            free_sites.release(channels+9*previous->cid,previous->x,w);
            id=previous->cid; site=previous->x;
            best=distance(i,site,previous->y);
        }
        offer(output[4*i+2]);
        for (I dy=0;dy<rows && (dy-1)*row_height<best;++dy) {
            if (cy+dy<rows) for (I cid:by_row[cy+dy]) offer(cid);
            if (dy && cy>=dy) for (I cid:by_row[cy-dy]) offer(cid);
        }
        if (id<0) {if (!trial) reg.valid=false; return;}
        const I *c=channels+9*id;
        free_sites.occupy(c,site,w);
        if (previous) {
            *previous={i,site,c[0],id};
            return;
        }
        pack.push_back({i,site,c[0],id});
    };
    // Descending footprint order keeps scarce contiguous space available.
    // Once only single-row cells remain, compact the multi-row reservations.
    const auto split=std::find_if(priority.rbegin(),priority.rend(),[&](I i){return height(i)>1;}).base();
    for (auto it=priority.begin();it!=split;++it) {
        const I i=*it;
        reserve(i,height(i)>1?lattice[i]->tall:lattice[i]->unit,nullptr);
    }
    for (int pass=0;pass<3;++pass) {
        bool changed=false;
        for (size_t j=0;j<pack.size();++j) {
            auto &v=pack[(pass&1)?j:pack.size()-1-j];
            const I x=v.x,y=v.y;
            reserve(v.id,lattice[v.id]->unit,&v);
            changed|=(x!=v.x || y!=v.y);
        }
        if (!changed) break;
    }
    // A short relocation of a tall cell can unlock a much closer slot for
    // another height group. Test the complete set before changing the index.
    std::vector<std::set<std::pair<I,I>>> reserved(rows);
    std::vector<I> index(n,-1);
    auto mark=[&](Change p,bool add) {
        for (I row=p.y;row<p.y+height(p.id);++row) {
            if (add) reserved[row].emplace(p.x,p.id);
            else reserved[row].erase({p.x,p.id});
        }
    };
    for (I j=0;j<I(pack.size());++j) {
        index[pack[j].id]=j;
        mark(pack[j],true);
    }
    auto shift=[&](Change &item,I cid,I site) {
        const I *c=channels+9*cid;
        const I i=item.id,y=c[0],w=width(i);
        const L d=distance(i,site,y);
        if (d>=distance(i,item.x,item.y)) return false;
        std::array<I,5> blockers;
        int count=0;
        for (I row=y;row<y+height(i);++row) {
            const auto &line=reserved[row];
            auto at=line.lower_bound({site,-1});
            if (at!=line.begin() && std::prev(at)->first+width(std::prev(at)->second)>site) --at;
            for (;at!=line.end() && at->first<site+w;++at) {
                const I j=at->second;
                if (j==i || std::find(blockers.begin(),blockers.begin()+count,j)!=blockers.begin()+count) continue;
                if (count==5 || (height(i)==1 && height(j)>1)) return false;
                blockers[count++]=j;
            }
        }
        auto release=[&](Change a){free_sites.release(channels+9*a.cid,a.x,width(a.id));};
        auto occupy=[&](Change a){free_sites.occupy(channels+9*a.cid,a.x,width(a.id));};
        release(item);
        for (I j=0;j<count;++j) release(pack[index[blockers[j]]]);
        if (free_sites.nearest(c,w,site,true)==site) {
            Change target{i,site,y,cid};
            occupy(target);
            double gain=weights[height(i)]*(distance(i,item.x,item.y)-d);
            const size_t saved_size=pack.size();
            std::sort(blockers.begin(),blockers.begin()+count,[&](I a,I b) {
                return weights[height(a)]>weights[height(b)];
            });
            for (I j=0;j<count;++j) {
                const I b=blockers[j];
                const Change before=pack[index[b]];
                reserve(b,lattice[b]->unit,nullptr,true);
                if (pack.size()!=saved_size+j+1) {gain=-1; break;}
                const Change after=pack.back();
                const L dist=distance(b,after.x,after.y);
                if (dist>limit || dist>peak) {gain=-1;break;}
                gain+=weights[height(b)]*(distance(b,before.x,before.y)-dist);
            }
            if (gain>1e-5) {
                mark(item,false);
                item=target;
                for (I j=0;j<count;++j) {
                    Change &q=pack[index[blockers[j]]];
                    mark(q,false);
                    q=pack[saved_size+j];
                    mark(q,true);
                }
                mark(item,true);
                pack.resize(saved_size);
                return true;
            }
            while (pack.size()>saved_size) {release(pack.back());pack.pop_back();}
            release(target);
        }
        occupy(item);
        for (I j=0;j<count;++j) occupy(pack[index[blockers[j]]]);
        return false;
    };
    for (I pass=0;pass<3;++pass) {
        bool changed=false;
        for (I k=0;k<I(pack.size());++k) {
            auto &p=pack[pass%2?k:pack.size()-1-k];
            const I i=p.id,h=height(i);
            const I unit=lattice[i]->unit;
            const I seed=lattice[i]->start+unit*I(std::lround((double(original[2*i]-ox)/pitch-lattice[i]->start)/unit));
            const I cy=I(std::lround(double(original[2*i+1]-oy)/row_height));
            for (I r=0;r<=3 && (r-1)*row_height<distance(i,p.x,p.y);++r) {
                for (I y:{cy+r,cy-r}) {
                    if (y>=0 && y<rows) for (I id:by_row[y]) {
                        const I *c=channels+9*id;
                        if (c[1]!=h || c[2]!=cell_index[2*i+1] || c[4]-c[3]<width(i)) continue;
                        if ((orientation(i,y)&1) && !flip_y[master(i)]) continue;
                        if (!(h%2) && row_pg[y]!=templates[3*master(i)+2]) continue;
                        const I w=width(i),center=clamp_site(seed,c[3],c[4]-w);
                        changed|=shift(p,id,center);
                        if (pass==0 || distance(i,center,y)>=distance(i,p.x,p.y)) continue;
                        std::vector<I> edges;
                        for (I row=y;row<y+h;++row) {
                            const auto &line=reserved[row];
                            auto at=line.lower_bound({center,-1});
                            if (at!=line.begin()) --at;
                            for (;at!=line.end() && at->first<center+w;++at) {
                                if (at->second==i) continue;
                                const I end=at->first+width(at->second);
                                if (end<=center) continue;
                                if (at->first-w>=c[3]) edges.push_back(at->first-w);
                                if (end+w<=c[4]) edges.push_back(end);
                            }
                        }
                        std::sort(edges.begin(),edges.end());
                        edges.erase(std::unique(edges.begin(),edges.end()),edges.end());
                        for (I x:edges) changed|=shift(p,id,x);
                    }
                    if (!r) break;
                }
            }
        }
        if (!changed) break;
    }
    const size_t first_single=pack.size();
    for (auto it=split;it!=priority.end();++it) reserve(*it,lattice[*it]->unit,nullptr);
    // Allow one exchange of local space after refilling single-row sites.
    for (I j=I(first_single);j<I(pack.size());++j) {
        index[pack[j].id]=j;
        mark(pack[j],true);
    }
    for (I j=I(first_single);j<I(pack.size());++j) {
        auto &p=pack[j];
        const I i=p.id,w=width(i);
        if (distance(i,p.x,p.y)*2<row_height) continue;
        const I unit=lattice[i]->unit;
        const I cx=lattice[i]->start+unit*I(std::lround((double(original[2*i]-ox)/pitch-lattice[i]->start)/unit));
        const I cy=I(std::lround(double(original[2*i+1]-oy)/row_height));
        for (I y:{cy,cy-1,cy+1}) {
            if (y<0 || y>=rows || distance(i,cx,y)>=distance(i,p.x,p.y)) continue;
            if ((orientation(i,y)&1) && !flip_y[master(i)]) continue;
            for (I id:by_row[y]) {
                const I *c=channels+9*id;
                if (c[1]!=1 || c[2]!=cell_index[2*i+1] || c[4]-c[3]<w) continue;
                shift(p,id,clamp_site(cx,c[3],c[4]-w));
            }
        }
    }
    for (const auto &p:pack) {
        const I i=p.id,h=height(i);
        auto &reg=*lattice[i];
        const L best=distance(i,p.x,p.y);
        reg.proposed+=weights[h]*best;
        reg.new_peak=std::max(reg.new_peak,best);
        if (best>limit) reg.valid=false;
        stats[66]+=weights[h]*best;
        stats[67]+=best>limit;
        stats[68]=std::max(stats[68],double(best));
        stats[69]+=h>1 ? weights[h]*(distance(i,output[4*i],output[4*i+1])-best) : 0;
    }
    {
        for (auto p:pack) {
            const auto &reg=*lattice[p.id];
            if (!reg.valid || reg.proposed>=reg.cost) continue;
            // A larger maximum is affordable only if the global displacement
            // product improves. Frozen over-limit cells already bound the peak.
            if (reg.new_peak>peak && (reg.cost-reg.proposed)*(100*row_height+reg.new_peak)
                <=saved*(reg.new_peak-peak)) continue;
            ++stats[70];
            output[4*p.id]=p.x; output[4*p.id+1]=p.y; output[4*p.id+2]=p.cid;
        }

    }
    stats[71]=elapsed(pack_start);
    stats[72]=priority.size()-pack.size();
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
    NetBoxes nets(n,terminals,sizes[2]);
    std::vector<Change> initial;
    initial.reserve(n);
    double sum=0.,over=0.;
    std::map<L,I> histogram;
    for (I i=0;i<n;++i) {
        I x=output[4*i],y=output[4*i+1];
        initial.push_back({i,x,y,output[4*i+2]});
        nets.stage(i,orientation(i,y),ox+x*pitch,oy+y*row_height);
        sum+=movement[i]*weights[height(i)];
        if (movement[i]>limit) over+=movement[i];
        ++histogram[movement[i]];
    }
    nets.finish(initial,true);
    stats[20]=nets.gp; stats[21]=nets.length;
    stats[16]=elapsed(started);
    started=Clock::now();
    std::vector<std::vector<const L*>> master_pins(shape[1]), obstacles(rows);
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
    std::vector<std::map<I,std::vector<Point>>> cache(rows);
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
        for (I j=1;j<std::min<I>(8,rows);++j) workers.emplace_back(fill);
        fill();
        for (auto &worker:workers) worker.join();
    }
    I bad=std::accumulate(pin_count.begin(),pin_count.end(),I(0));
    stats[18]=bad;
    stats[17]=elapsed(started);
    // Only the original tail uses the full gap search.
    const I tail=selected;
    for (I j=tail;j<n;++j) {
        I i=order[j];
        if (pin_count[i]) ++stats[26];
        if (pin_count[i] || height(i)>1) order[selected++]=i;
    }
    order.resize(selected);
    stats[0]=selected;
    started=Clock::now();
    std::vector<std::vector<std::pair<L,I>>> options(selected);
    auto collect_options=[&](I local) {
        I cell=order[local];
        options[local].clear();
        // Vertical distance alone bounds every site's displacement in a row.
        // Keep the rounded boundary rows and apply the exact strict test below.
        const L y=original[2*cell+1]-oy;
        const I first=I(std::max<L>(0,(y-movement[cell])/row_height));
        const I last=I(std::min<L>(rows-1,(y+movement[cell])/row_height));
        const double gp=double(original[2*cell]-ox)/pitch;
        for (I row=first;row<=last;++row) for (I id:by_row[row]) {
            const I *channel=channels+9*id;
            if (channel[1]!=height(cell) || channel[2]!=cell_index[2*cell+1] || channel[4]-channel[3]<width(cell)) continue;
            I o=orientation(cell,channel[0]);
            if ((o==1 || o==3) && !flip_y[master(cell)]) continue;
            if (!(height(cell)%2) && row_pg[channel[0]]!=templates[3*master(cell)+2]) continue;
            I left=channel[3],right=channel[4]-width(cell);
            I a=clamp_site(I(std::floor(gp)),left,right),b=clamp_site(I(std::ceil(gp)),left,right);
            L lower=std::min(distance(cell,a,channel[0]),distance(cell,b,channel[0]));
            ++stats[2];
            if (lower<movement[cell]) options[local].push_back({lower,id});
        }
        std::sort(options[local].begin(),options[local].end());
    };
    for (I local=0;local<selected;++local) {
        if (local>=tail && height(order[local])==1) continue;
        collect_options(local);
        if (local<tail) stats[1]+=options[local].empty();
    }
    stats[12]=elapsed(started);
    const auto index_start=Clock::now();
    EmptyIntervals empty(strips,resources);
    std::vector<std::set<std::pair<I,I>>> occupants(rows);
    std::vector<std::set<std::pair<I,I>>> tall(rows);
    for (I cell=0;cell<n;++cell) {
        empty.occupy(channels+9*output[4*cell+2],output[4*cell],width(cell));
        for (I row=output[4*cell+1];row<output[4*cell+1]+height(cell);++row) {
            occupants[row].insert({output[4*cell],cell});
            if (height(cell)>1) tall[row].insert({output[4*cell],cell});
        }
    }
    auto side=[&](I cell,bool right,I row) { return edge_types[2*cell+I(right!=(orientation(cell,row)>=2))]; };
    const I max_spacing=*std::max_element(spacing,spacing+edge_count*edge_count);
    const bool active=max_spacing && active_spacing(n,edge_types,edge_count,spacing);
    using Pair=std::pair<I,I>;
    auto violates=[&](I a,I x,I y,I b,I u,I v) {
        const I required=spacing[side(a,true,y)*edge_count+side(b,false,v)];
        return u-x-width(a)<required;
    };
    std::vector<Pair> lost,gained;
    auto unique_count=[](std::vector<Pair> &p) {
        std::sort(p.begin(),p.end());
        return I(std::unique(p.begin(),p.end())-p.begin());
    };
    if (active) for (const auto &line:occupants) {
        I last=-1;
        for (auto a:line) {
            const I i=a.second;
            if (last>=0 && violates(last,output[4*last],output[4*last+1],i,a.first,output[4*i+1]))
                gained.emplace_back(last,i);
            last=i;
        }
    }
    I edges=unique_count(gained);
    stats[27]=edges;
    std::vector<Change> plan,best,block;
    // The target has been removed from the row set. Account for the old
    // and new neighbor pairs of the entire contiguous insertion window.
    auto edge_delta=[&](const std::vector<Change> &moves) {
        if (!active) return 0;
        const Change &m=moves.front();
        lost.clear(); gained.clear();
        for (I y=m.y;y<m.y+height(m.id);++y) {
            const auto &line=occupants[y];
            block.clear();
            for (size_t j=1;j<moves.size();++j)
                if (moves[j].y==y) block.push_back(moves[j]);
            std::sort(block.begin(),block.end(),[](const Change &a,const Change &b){return a.x<b.x;});
            const I start=block.empty()?m.x:output[4*block[0].id];
            auto at=line.lower_bound({start,-1});
            I prior=at==line.begin()?-1:std::prev(at)->second;
            I left=prior;
            auto old_edge=[&](I i,I j) {
                if (i>=0 && j>=0 && violates(i,output[4*i],output[4*i+1],j,output[4*j],output[4*j+1]))
                    lost.emplace_back(i,j);
            };
            for (auto p:block) {
                old_edge(prior,p.id);
                prior=p.id;
                ++at;
            }
            const I right=at==line.end()?-1:at->second;
            old_edge(prior,right);
            Change last{left,0,0,0};
            if (left>=0) {last.x=output[4*left];last.y=output[4*left+1];}
            auto append=[&](Change next) {
                if (last.id>=0 && violates(last.id,last.x,last.y,next.id,next.x,next.y))
                    gained.emplace_back(last.id,next.id);
                last=next;
            };
            for (auto p:block) if (p.x<m.x) append(p);
            append(m);
            for (auto p:block) if (p.x>m.x) append(p);
            if (right>=0) append({right,output[4*right],output[4*right+1],output[4*right+2]});
        }
        return unique_count(gained)-unique_count(lost);
    };
    auto position=[&](I i) {return Change{i,output[4*i],output[4*i+1],output[4*i+2]};};
    auto release=[&](Change p) {
        empty.release(channels+9*p.cid,p.x,width(p.id));
        for (I y=p.y;y<p.y+height(p.id);++y) {
            occupants[y].erase({p.x,p.id});
            if (height(p.id)>1) tall[y].erase({p.x,p.id});
        }
    };
    auto occupy=[&](const Change &p) {
        empty.occupy(channels+9*p.cid,p.x,width(p.id));
        for (I y=p.y;y<p.y+height(p.id);++y) {
            occupants[y].insert({p.x,p.id});
            if (height(p.id)>1) tall[y].insert({p.x,p.id});
        }
    };
    // A tall neighbor [a,b) forbids starting at sites a-w+1 through b-1.
    // Jump beyond the forbidden interval and intersect all covered rows again.
    auto nearest_tall_gap=[&](const I *c,I w,I x,bool right) {
        while (c[3]<=x && x<=c[4]-w) {
            const I start=x;
            for (I y=c[0];y<c[0]+c[1];++y) {
                const auto &line=tall[y];
                auto it=line.lower_bound({x,-1});
                if (it!=line.begin() && std::prev(it)->first+width(std::prev(it)->second)>x) --it;
                if (it!=line.end() && it->first<x+w)
                    x=right ? it->first+width(it->second) : it->first-w;
            }
            if (x==start) return x;
        }
        return right ? NO_RIGHT : NO_LEFT;
    };
    auto price=[&](double disp,double excess,L max_d,I count,double wire) {
        const double mm=1+double(max_d)/(100*row_height)*std::max(1.,excess/limit);
        const double dh=nets.gp ? std::max(0.,wire/nets.gp-1.) : 0.;
        return disp*mm*(1+dh+std::min(.2,double(count)/n));
    };
    std::vector<I> single_strip(resources,-1);
    for (I id=0;id<channel_count;++id)
        if (channels[9*id+1]==1) single_strip[channels[9*id+5]]=id;
    std::vector<std::pair<I,I>> blockers;
    stats[13]=elapsed(index_start);
    started=Clock::now();
    // Later insertions may open useful sites for tall cells already visited.
    // Reuse the original indices so all sweeps share the sorted distance bounds.
    std::vector<I> tall_order;
    for (I j=selected;j>0;--j) {
        const I i=order[j-1];
        if (height(i)>1) tall_order.push_back(j-1);
    }
    std::vector<unsigned char> moving(n);
    std::vector<I> shifted(n,-1), pending, anchors;
    auto visit=[&](I local,bool revisit,bool push_only=false,bool pin_pass=false) {
        I cell=order[local],w=width(cell);
        const Change old=position(cell);
        const L previous_distance=movement[cell];
        if (local>=tail && !pin_count[cell] && height(cell)==1) return;
        const L max_d=histogram.rbegin()->first;
        const double gp=double(original[2*cell]-ox)/pitch;
        release(old);
        plan.assign(1,old);
        const I base_edges=edges-edge_delta(plan);
        double best_price=price(sum,over,max_d,bad+edges,nets.length);
        best.clear();
        I best_edges=edges;
        bool best_spill=false,testing_interval=false,best_interval=false;
        bool extra_channel=false, best_extra=false;
        auto evaluate=[&](bool commit,I spill_edges=-1) {
            double delta=0.,excess=0.;
            I pins_delta=0;
            for (auto p:plan) {
                const I i=p.id;
                const L d=distance(i,p.x,p.y);
                if (d>max_d || (d>limit && d>movement[i])) return;
                delta+=weights[height(i)]*(d-movement[i]);
                excess+=(d>limit?d:0)-(movement[i]>limit?movement[i]:0);
                pins_delta+=risk(i,p.x,p.y)-pin_count[i];
            }
            const I next_edges=commit ? best_edges : (spill_edges>=0 ? spill_edges : base_edges+edge_delta(plan));
            if (pin_pass && (pins_delta>=0 || next_edges>edges)) return;
            if (!commit && nets.gp) {
                // Moving one terminal can shrink its net's bounding box by at
                // most its L1 movement. Keep one DBU of rounding slack per axis.
                double max_drop=0;
                for (auto p:plan) {
                    const auto prev=position(p.id);
                    if (orientation(p.id,p.y)!=orientation(p.id,prev.y)) {
                        max_drop=nets.length;
                        break;
                    }
                    const L travel=std::abs(p.x-prev.x)*pitch+std::abs(p.y-prev.y)*row_height;
                    max_drop+=double(travel+2)*nets.owned[p.id].size();
                }
                const double lower=price(sum+delta,over+excess,max_d,bad+pins_delta+next_edges,nets.length-max_drop);
                if (lower>=best_price) {
                    ++stats[60];
                    return;
                }
            }
            for (auto p:plan)
                nets.stage(p.id,orientation(p.id,p.y),ox+p.x*pitch,oy+p.y*row_height);
            const double wire_delta=nets.finish(plan,commit);
            if (commit) {
                edges=next_edges; sum+=delta; over+=excess; bad+=pins_delta;
                return;
            }
            ++stats[23];
            const double q=price(sum+delta,over+excess,max_d,bad+pins_delta+next_edges,nets.length+wire_delta);
            if (q<best_price-1e-7) {
                best_price=q; best=plan; best_edges=next_edges; best_spill=spill_edges>=0;
                best_interval=testing_interval;
                best_extra=extra_channel;
            }
        };
        // For each affected row, split the colliding singles by their centers.
        // Push outward until reaching free space. No other tall cell moves.
        auto insert=[&](I id,I x) {
            const I *c=channels+9*id;
            if ((x==old.x && id==old.cid) || distance(cell,x,c[0])>max_d) return;
            if ((revisit || extra_channel) && distance(cell,x,c[0])>=movement[cell]) return;
            plan.assign(1,Change{cell,x,c[0],id});
            for (I y=c[0];y<c[0]+height(cell);++y) {
                const auto &line=occupants[y];
                auto at=line.lower_bound({x,-1});
                if (at!=line.begin() && std::prev(at)->first+width(std::prev(at)->second)>x) --at;
                while (at!=line.end() && 2LL*at->first+width(at->second)<2LL*x+w) ++at;
                auto left=at;
                I end=x;
                while (left!=line.begin()) {
                    --left;
                    const I i=left->second;
                    if (left->first+width(i)<=end) break;
                    const I cid=output[4*i+2];
                    end-=width(i);
                    if (height(i)>1 || end<channels[9*cid+3]) return;
                    plan.push_back({i,end,y,cid});
                }
                I begin=x+w;
                while (at!=line.end() && at->first<begin) {
                    const I i=at->second,cid=output[4*i+2];
                    if (height(i)>1 || begin+width(i)>channels[9*cid+4]) return;
                    plan.push_back({i,begin,y,cid});
                    begin+=width(i);
                    ++at;
                }
            }
            evaluate(false);
        };
        // For a tall cell, let only the directly intersected singles leave
        // their row. The trial owns the free-interval index until rollback.
        auto spill=[&](I id,I x) {
            const I *target=channels+9*id;
            const I y=target[0];
            if (height(cell)==1 || distance(cell,x,y)>=movement[cell]) return;
            ++stats[29];
            blockers.clear();
            for (I row=y;row<y+height(cell);++row) {
                const auto &line=occupants[row];
                auto it=line.lower_bound({x,-1});
                if (it!=line.begin() && std::prev(it)->first+width(std::prev(it)->second)>x) --it;
                for (;it!=line.end() && it->first<x+w;++it) {
                    if (height(it->second)>1) return;
                    blockers.emplace_back(0,it->second);
                }
            }
            if (blockers.empty()) return; // Also tried by the ordinary insertion.

            // Marginal spacing change of inserting a single in a vacant gap.
            // Neighbor coordinates in the index include earlier trial moves.
            auto single_edges=[&](Change p) {
                if (!active) return 0;
                const auto &line=occupants[p.y];
                auto b=line.lower_bound({p.x,-1});
                auto bottom=[&](I i) {
                    return i==cell ? y : (height(i)==1 ? p.y : output[4*i+1]);
                };
                I change=0;
                if (b!=line.end()) change+=violates(p.id,p.x,p.y,b->second,b->first,bottom(b->second));
                if (b!=line.begin()) {
                    auto a=std::prev(b);
                    change+=violates(a->second,a->first,bottom(a->second),p.id,p.x,p.y);
                    if (b!=line.end())
                        change-=violates(a->second,a->first,bottom(a->second),b->second,b->first,bottom(b->second));
                }
                return change;
            };
            I trial_edges=base_edges;
            for (auto b:blockers) {
                const Change p=position(b.second);
                release(p);
                trial_edges-=single_edges(p);
            }
            plan.assign(1,Change{cell,x,y,id});
            trial_edges+=edge_delta(plan);
            occupy(plan.front());

            // Recompute the closest left/right gaps after every reservation.
            // Include every single-row resource freed by the old footprint.
            auto find_gap=[&](I i,Change &choice) {
                const I *source=channels+9*old.cid;
                const I size=width(i);
                const I seed=I(std::lround(double(original[2*i]-ox)/pitch));
                I ids[7]={output[4*i+2],near_ids[2*i],near_ids[2*i+1]};
                for (I j=0;j<source[1];++j) ids[3+j]=single_strip[source[5+j]];
                I available=0;
                L best_distance=std::numeric_limits<L>::max();
                for (I j=0;j<3+source[1];++j) {
                    I cid=ids[j];
                    if (cid<0 || std::find(ids,ids+j,cid)!=ids+j) continue;
                    const I *c=channels+9*cid;
                    if (c[1]!=1 || c[2]!=cell_index[2*i+1] || c[4]-c[3]<size) continue;
                    if ((orientation(i,c[0])&1) && !flip_y[master(i)]) continue;
                    const I start=clamp_site(seed,c[3],c[4]-size);
                    for (bool right:{false,true}) {
                        const I u=empty.nearest(c,size,start,right);
                        if (u==NO_LEFT || u==NO_RIGHT) continue;
                        const L d=distance(i,u,c[0]);
                        if (d<=max_d && (d<=limit || d<=movement[i])) {
                            ++available;
                            if (d<best_distance) { choice={i,u,c[0],cid}; best_distance=d; }
                        }
                        if (u==start) break;
                    }
                }
                return available;
            };
            Change dest{};
            for (auto &b:blockers) b.first=find_gap(b.second,dest);
            std::sort(blockers.begin(),blockers.end());
            if (blockers.front().first) {
                for (auto b:blockers) {
                    if (!find_gap(b.second,dest)) break;
                    trial_edges+=single_edges(dest);
                    occupy(dest);
                    plan.push_back(dest);
                }
            }
            if (plan.size()==blockers.size()+1) {
                ++stats[30];
                evaluate(false,trial_edges);
            }
            for (auto p:plan) release(p);
            for (auto b:blockers) occupy(position(b.second));
        };
        // Split all covered rows at a common center. Push the immediate
        // neighbors outward only as far as needed, preserving their order.
        auto push_neighbors=[&](I id,I x) {
            const I y=channels[9*id];
            if (distance(cell,x,y)>=movement[cell]) return;
            ++stats[56];
            std::array<Pair,4> split;
            plan.assign(1,Change{cell,x,y,id});
            pending.clear();
            const L center=2LL*x+w;
            bool valid=true, pushed_tall=false;
            auto require_space=[&](I i,I boundary,bool right) {
                if (i<0 || !valid) return;
                const I start=right ? boundary : boundary-width(i);
                const I at=shifted[i];
                const I prior=at<0 ? output[4*i] : plan[at].x;
                if (right ? start<=prior : start>=prior) return;
                const auto p=position(i);
                const I *c=channels+9*p.cid;
                // Bound the ripple so a single trial stays local.
                if (start<c[3] || start+width(i)>c[4] || (at<0 && plan.size()>=16)) {
                    valid=false;
                    return;
                }
                if (at<0) {
                    shifted[i]=I(plan.size());
                    plan.push_back(p);
                    pushed_tall|=height(i)>1;
                }
                plan[shifted[i]].x=start;
                pending.push_back(i);
            };
            for (I row=y;row<y+height(cell) && valid;++row) {
                const auto &line=occupants[row];
                auto it=line.lower_bound({x,-1});
                if (it!=line.begin() && 2LL*std::prev(it)->first+width(std::prev(it)->second)>=center) --it;
                while (it!=line.end() && 2LL*it->first+width(it->second)<center) ++it;
                const I l=it==line.begin() ? -1 : std::prev(it)->second;
                const I r=it==line.end() ? -1 : it->second;
                split[row-y]={l,r};
                require_space(l,x,false);
                require_space(r,x+w,true);
            }
            for (size_t k=0;valid && k<pending.size();++k) {
                const I i=pending[k];
                const auto p=plan[shifted[i]];
                const bool right=p.x>output[4*i];
                for (I row=p.y;row<p.y+height(i);++row) {
                    const auto &line=occupants[row];
                    auto it=line.find({output[4*i],i});
                    if (right) {
                        if (++it!=line.end()) require_space(it->second,p.x+width(i),true);
                    } else if (it!=line.begin()) {
                        require_space(std::prev(it)->second,p.x,false);
                    }
                }
            }
            if (valid && pushed_tall) {
                ++stats[57];
                lost.clear(); gained.clear();
                auto proposed=[&](I i) {
                    return i==cell ? plan.front() : shifted[i]<0 ? position(i) : plan[shifted[i]];
                };
                auto after_edge=[&](I i,I j) {
                    if (i<0 || j<0) return;
                    const auto a=proposed(i),b=proposed(j);
                    if (violates(i,a.x,a.y,j,b.x,b.y)) gained.emplace_back(i,j);
                };
                auto account=[&](I row,I i,I j) {
                    if (i<0 || j<0) return;
                    if (violates(i,output[4*i],output[4*i+1],j,output[4*j],output[4*j+1]))
                        lost.emplace_back(i,j);
                    if (row<y || row>=y+height(cell) || split[row-y]!=Pair{i,j}) after_edge(i,j);
                };
                if (active) {
                    for (I row=y;row<y+height(cell);++row) {
                        auto cut=split[row-y];
                        account(row,cut.first,cut.second);
                        after_edge(cut.first,cell);
                        after_edge(cell,cut.second);
                    }
                    for (size_t j=1;j<plan.size();++j) {
                        const auto p=plan[j];
                        for (I row=p.y;row<p.y+height(p.id);++row) {
                            const auto &line=occupants[row];
                            auto it=line.find({output[4*p.id],p.id});
                            if (it!=line.begin()) account(row,std::prev(it)->second,p.id);
                            if (++it!=line.end()) account(row,p.id,it->second);
                        }
                    }
                }
                evaluate(false,base_edges+unique_count(gained)-unique_count(lost));
                best_spill=false;
            }
            for (size_t k=1;k<plan.size();++k) shifted[plan[k].id]=-1;
        };
        if (pin_pass) {
            // Only try the two bordering rows. Reuse the insertion search and
            // charge the pin, edge and wire changes of all displaced cells.
            for (I y:{old.y-1,old.y+1}) {
                if (y<0 || y>=rows) continue;
                if ((orientation(cell,y)&1) && !flip_y[master(cell)]) continue;
                for (I id:by_row[y]) {
                    const I *c=channels+9*id;
                    if (c[1]!=1 || c[2]!=cell_index[2*cell+1] || c[4]-c[3]<w) continue;
                    const I seed=clamp_site(I(std::lround(gp)),c[3],c[4]-w);
                    const I aligned=clamp_site(old.x,c[3],c[4]-w);
                    for (I x:{seed,aligned}) {
                        if (distance(cell,x,y)<=std::max<double>(limit,movement[cell]) &&
                            risk(cell,x,y)<pin_count[cell]) {
                            ++stats[61];
                            insert(id,x);
                        }
                        if (seed==aligned) break;
                    }
                }
            }
        }
        if (!pin_pass && !revisit && local<tail) for (auto option:options[local]) {
            const I *c=channels+9*option.second;
            for (bool direction:{false,true}) {
                const I seed=clamp_site(I(direction ? std::ceil(gp):std::floor(gp)),c[3],c[4]-w);
                ++stats[3];
                const I near=empty.nearest(c,w,seed,direction);
                if (near==NO_LEFT || near==NO_RIGHT) continue;
                if (distance(cell,near,c[0])<movement[cell]) insert(option.second,near);
                if (max_spacing) {
                    const auto bounds=empty.window(c,w,near);
                    if (bounds.second-bounds.first>=2*max_spacing) {
                        const I shifted=clamp_site(I(std::lround(gp)),bounds.first+max_spacing,bounds.second-max_spacing);
                        if (shifted!=near && distance(cell,shifted,c[0])<movement[cell]) insert(option.second,shifted);
                    }
                }
            }
        }
        const I chosen[3]={old.cid,near_ids[2*cell],near_ids[2*cell+1]};
        const I extra_count=height(cell)>1 ? I(options[local].size()) : 0;
        for (I k=0;!pin_pass && k<3+extra_count;++k) {
            extra_channel=k>=3;
            if (extra_channel && options[local][k-3].first>=movement[cell]) break;
            const I id=extra_channel ? options[local][k-3].second : chosen[k];
            const I seen=std::min<I>(k,3);
            if (id<0 || std::find(chosen,chosen+seen,id)!=chosen+seen) continue;
            stats[51]+=extra_channel;
            const I *c=channels+9*id;
            if (c[1]!=height(cell) || c[2]!=cell_index[2*cell+1] || c[4]-c[3]<w) continue;
            const I o=orientation(cell,c[0]);
            if ((o&1) && !flip_y[master(cell)]) continue;
            if (!(height(cell)%2) && row_pg[c[0]]!=templates[3*master(cell)+2]) continue;
            const I seed=clamp_site(I(std::lround(gp)),c[3],c[4]-w);
            if (push_only) {
                push_neighbors(id,seed);
                if (distance(cell,seed,c[0])>=movement[cell]) continue;
                // At a blocking edge the insertion stops pushing one neighbor.
                // Try each distinct such coordinate inside the displacement bound.
                anchors.clear();
                for (I row=c[0];row<c[0]+height(cell);++row) {
                    const auto &line=tall[row];
                    auto it=line.lower_bound({seed,-1});
                    if (it!=line.begin() && std::prev(it)->first+width(std::prev(it)->second)>seed) --it;
                    for (;it!=line.end() && it->first<seed+w;++it) {
                        for (I u:{it->first-w,it->first+width(it->second)}) {
                            if (u<c[3] || u>c[4]-w || distance(cell,u,c[0])>=movement[cell]) continue;
                            if (std::find(anchors.begin(),anchors.end(),u)==anchors.end()) anchors.push_back(u);
                        }
                    }
                }
                for (I u:anchors) push_neighbors(id,u);
                continue;
            }
            insert(id,seed);
            spill(id,seed);
            if (height(cell)>1 && distance(cell,seed,c[0])<movement[cell]) {
                testing_interval=true;
                for (bool right:{false,true}) {
                    const I x=nearest_tall_gap(c,w,seed,right);
                    if (x==seed) break;
                    if (x==NO_LEFT || x==NO_RIGHT || distance(cell,x,c[0])>=movement[cell]) continue;
                    ++stats[32];
                    insert(id,x);
                    spill(id,x);
                }
                testing_interval=false;
            }
            const auto &events=profile(cell,c[0]);
            if (!risk_at(events,seed)) continue;
            // The nearest clean site on either side is an event boundary.
            auto p=std::upper_bound(events.begin(),events.end(),Point{seed,std::numeric_limits<int>::max()});
            auto l=p;
            while (l!=events.begin() && std::prev(l)->second>0) --l;
            if (l!=events.end() && l->first>c[3]) insert(id,I(l->first-1));
            while (p!=events.end() && p->second>0) ++p;
            if (p!=events.end() && p->first<=c[4]-w) insert(id,I(p->first));
        }
        // If the target is stuck, translate the touching cells together.
        // The first gap or channel wall bounds the common step in all rows.
        const I toward=I(std::lround(gp))-old.x;
        if (!push_only && best.empty() && height(cell)>1 && toward) {
            ++stats[53];
            // Only the ordered neighbor sets are read by this trial.
            for (I y=old.y;y<old.y+height(cell);++y) occupants[y].insert({old.x,cell});
            const I sign=toward>0 ? 1 : -1;
            I step=std::abs(toward);
            plan.assign(1,old);
            moving[cell]=1;
            for (size_t k=0;k<plan.size() && step;++k) {
                const auto p=plan[k];
                const I *c=channels+9*p.cid;
                step=std::min(step,sign>0 ? c[4]-p.x-width(p.id) : p.x-c[3]);
                for (I y=p.y;y<p.y+height(p.id) && step;++y) {
                    const auto &line=occupants[y];
                    auto at=line.find({p.x,p.id});
                    if (sign>0) {
                        if (++at==line.end()) continue;
                    } else {
                        if (at==line.begin()) continue;
                        --at;
                    }
                    const I j=at->second;
                    if (moving[j]) continue;
                    const I gap=sign>0 ? at->first-p.x-width(p.id) : p.x-at->first-width(j);
                    if (gap) step=std::min(step,gap);
                    else {moving[j]=1;plan.push_back(position(j));}
                }
            }
            if (step>0 && plan.size()>1) {
                ++stats[54];
                // Internal gaps stay fixed. Count changing boundary pairs once.
                lost.clear(); gained.clear();
                if (active) for (auto p:plan) {
                    auto boundary=[&](Change a,Change b) {
                        if (moving[a.id] && moving[b.id]) return;
                        if (violates(a.id,a.x,a.y,b.id,b.x,b.y)) lost.emplace_back(a.id,b.id);
                        if (moving[a.id]) a.x+=sign*step;
                        if (moving[b.id]) b.x+=sign*step;
                        if (violates(a.id,a.x,a.y,b.id,b.x,b.y)) gained.emplace_back(a.id,b.id);
                    };
                    for (I y=p.y;y<p.y+height(p.id);++y) {
                        const auto &line=occupants[y];
                        auto at=line.find({p.x,p.id});
                        if (at!=line.begin()) boundary(position(std::prev(at)->second),p);
                        if (++at!=line.end()) boundary(p,position(at->second));
                    }
                }
                for (auto &p:plan) p.x+=sign*step;
                extra_channel=false;
                evaluate(false,edges+unique_count(gained)-unique_count(lost));
                best_spill=false;
                stats[55]+=!best.empty();
            }
            for (auto p:plan) moving[p.id]=0;
            for (I y=old.y;y<old.y+height(cell);++y) occupants[y].erase({old.x,cell});
        }
        if (best.empty()) {occupy(old);return;}
        plan=best;
        evaluate(true);
        stats[62]+=pin_pass;
        stats[58]+=push_only;
        ++stats[4];
        stats[9]+=best[0].y!=old.y;
        stats[24]+=best.size()>1;
        stats[25]+=best.size()-1;
        stats[31]+=best_spill;
        stats[33]+=best_interval;
        stats[52]+=best_extra;
        for (size_t a=1;a<best.size();++a) release(position(best[a].id));
        for (auto p:best) {
            const I i=p.id;
            if (--histogram[movement[i]]==0) histogram.erase(movement[i]);
            movement[i]=distance(i,p.x,p.y);
            ++histogram[movement[i]];
            pin_count[i]=risk(i,p.x,p.y);
            output[4*i]=p.x; output[4*i+1]=p.y; output[4*i+2]=p.cid;
            occupy(p);
        }
        // Only the first pass may sacrifice target displacement for the group.
        if (height(cell)>1 && movement[cell]>previous_distance) collect_options(local);
    };
    for (I local=0;local<selected;++local) visit(local,false);
    auto current_price=[&]() {
        return price(sum,over,histogram.rbegin()->first,bad+edges,nets.length);
    };
    // Each sweep sees the placements committed by the previous sweep.
    for (I pass=0;pass<5 && !tall_order.empty();++pass) {
        const auto begin=Clock::now();
        const double before=stats[4], cost=current_price();
        for (I local:tall_order) visit(local,true);
        std::reverse(tall_order.begin(),tall_order.end());
        const double accepted=stats[4]-before;
        stats[34]+=tall_order.size();
        stats[35]+=accepted;
        stats[36+3*pass]=accepted;
        stats[37+3*pass]=elapsed(begin);
        stats[38+3*pass]=cost-current_price();
        if (!accepted) break;
    }
    const auto push_start=Clock::now();
    for (I local:tall_order) visit(local,true,true);
    stats[59]=elapsed(push_start);
    const auto pin_start=Clock::now();
    const I pins_before=bad;
    for (I local=0;local<selected;++local) {
        const I i=order[local];
        if (height(i)==1 && pin_count[i]) visit(local,false,false,true);
    }
    stats[63]=pins_before-bad;
    stats[64]=elapsed(pin_start);
    stats[19]=bad; stats[22]=nets.length; stats[28]=edges;
    stats[14]=elapsed(started);
    for (I cell=0;cell<n;++cell) {
        L d=distance(cell,output[4*cell],output[4*cell+1]);
        stats[6]+=d;stats[8]=std::max(stats[8],double(d));stats[11]+=d>maximum_rows*row_height;
    }
}
