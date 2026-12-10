// A single bounded tail sweep into actual empty intervals. No pin-risk model,
// DEF round trip, repeated global solve, or displacement of other cells.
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

struct WireContext { double lx,hx,ly,hy,old_span; };

extern "C" TAIL_EXPORT void repair_tail(
    const L *shape,const I *cell_index,const I *templates,const I *original,
    const I *placement,const I *strips,const I *channels,const I *row_pg,
    const I *row_orientation,const I *flip_y,const I *edge_types,const I *spacing,
    const I *net_ptr,const I *net_members,const float *fixed,
    double maximum_rows,double edge_weight,double wire_weight,double fraction,
    I *output,double *stats) {
    // shape=[N,M,R,C,S,E,F,T,originX,originY,pitch,rowHeight].
    const I n=I(shape[0]),rows=I(shape[2]),channel_count=I(shape[3]),resources=I(shape[4]);
    const I nets=I(shape[5]),edge_count=I(shape[7]);
    const L ox=shape[8],oy=shape[9],pitch=shape[10],row_height=shape[11];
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
    order.resize(selected); stats[0]=selected;
    auto started=Clock::now();
    std::vector<std::vector<std::pair<L,I>>> options(selected);
    for (I local=0;local<selected;++local) {
        I cell=order[local];
        for (I id=0;id<channel_count;++id) {
            const I *channel=channels+9*id;
            if (channel[1]!=height(cell) || channel[2]!=cell_index[2*cell+1] || channel[4]-channel[3]<width(cell)) continue;
            I o=orientation(cell,channel[0]);
            if ((o==1 || o==3) && !flip_y[master(cell)]) continue;
            if (!(height(cell)%2) && row_pg[channel[0]]!=templates[3*master(cell)+2]) continue;
            double gp=double(original[2*cell]-ox)/pitch;
            I left=channel[3],right=channel[4]-width(cell);
            I a=clamp_site(I(std::floor(gp)),left,right),b=clamp_site(I(std::ceil(gp)),left,right);
            L lower=std::min(distance(cell,a,channel[0]),distance(cell,b,channel[0]));
            ++stats[2];
            if (lower<movement[cell]) options[local].push_back({lower,id});
        }
        std::sort(options[local].begin(),options[local].end());
        stats[1]+=options[local].empty();
    }
    stats[12]=elapsed(started);
    if (stats[1]==selected) {
        stats[6]=stats[5];stats[8]=stats[7];stats[11]=stats[10];return;
    }
    started=Clock::now();
    EmptyIntervals empty(strips,resources);
    std::vector<std::set<std::pair<I,I>>> occupants(rows);
    for (I cell=0;cell<n;++cell) {
        empty.occupy(channels+9*output[4*cell+2],output[4*cell],width(cell));
        for (I row=output[4*cell+1];row<output[4*cell+1]+height(cell);++row)
            occupants[row].insert({output[4*cell],cell});
    }
    std::vector<std::vector<I>> cell_nets(n);
    std::vector<I> last(n,-1);
    for (I net=0;net<nets;++net) for (I p=net_ptr[net];p<net_ptr[net+1];++p) {
        I cell=net_members[p];
        if (cell<n && last[cell]!=net) { cell_nets[cell].push_back(net);last[cell]=net; }
    }
    stats[13]=elapsed(started);
    auto center=[&](I cell) -> std::array<double,2> {
        if (cell>=n) return {ox+fixed[2*(cell-n)]*pitch,oy+fixed[2*(cell-n)+1]*row_height};
        return {ox+(output[4*cell]+width(cell)*.5)*pitch,oy+(output[4*cell+1]+height(cell)*.5)*row_height};
    };
    auto side=[&](I cell,bool right,I row) { return edge_types[2*cell+I(right!=(orientation(cell,row)>=2))]; };
    I max_spacing=*std::max_element(spacing,spacing+edge_count*edge_count);
    auto edge_cost=[&](I cell,I x,I row) {
        std::set<I> seen;
        double value=0;
        for (I y=row;y<row+height(cell);++y) {
            const auto &line=occupants[y];
            auto next=line.lower_bound({x,-1});
            for (auto at=next;at!=line.end();++at) {
                L gap=L(at->first)-x-width(cell);
                if (gap>=max_spacing) break;
                I other=at->second;
                if (seen.insert(other).second) {
                    I a=side(cell,true,row),b=side(other,false,output[4*other+1]);
                    value+=std::max<L>(0,spacing[a*edge_count+b]-gap)*pitch;
                }
            }
            auto at=next;
            while (at!=line.begin()) {
                --at;
                I other=at->second;
                L gap=L(x)-at->first-width(other);
                if (gap>=max_spacing) break;
                if (seen.insert(other).second) {
                    I a=side(other,true,output[4*other+1]),b=side(cell,false,row);
                    value+=std::max<L>(0,spacing[a*edge_count+b]-gap)*pitch;
                }
            }
        }
        return value;
    };
    started=Clock::now();
    for (I local=0;local<selected;++local) {
        if (options[local].empty()) continue;
        I cell=order[local],old_x=output[4*cell],old_row=output[4*cell+1],old_channel=output[4*cell+2];
        empty.release(channels+9*old_channel,old_x,width(cell));
        for (I row=old_row;row<old_row+height(cell);++row) occupants[row].erase({old_x,cell});
        std::vector<WireContext> context;
        auto old=center(cell);
        for (I net:cell_nets[cell]) {
            double lx=INFINITY,hx=-INFINITY,ly=INFINITY,hy=-INFINITY;
            for (I p=net_ptr[net];p<net_ptr[net+1];++p) if (net_members[p]!=cell) {
                auto point=center(net_members[p]);
                lx=std::min(lx,point[0]);hx=std::max(hx,point[0]);
                ly=std::min(ly,point[1]);hy=std::max(hy,point[1]);
            }
            if (std::isfinite(lx)) context.push_back({lx,hx,ly,hy,
                std::max(hx,old[0])-std::min(lx,old[0])+std::max(hy,old[1])-std::min(ly,old[1])});
        }
        auto cost=[&](I x,I row) {
            double result=distance(cell,x,row)+edge_weight*edge_cost(cell,x,row);
            double cx=ox+(x+width(cell)*.5)*pitch,cy=oy+(row+height(cell)*.5)*row_height;
            for (const auto &wire:context) result+=wire_weight*(
                std::max(wire.hx,cx)-std::min(wire.lx,cx)+std::max(wire.hy,cy)-std::min(wire.ly,cy)-wire.old_span);
            return result;
        };
        I best_x=old_x,best_row=old_row,best_channel=old_channel;
        double best_cost=cost(old_x,old_row);
        for (auto option:options[local]) {
            const I *channel=channels+9*option.second;
            double gp=double(original[2*cell]-ox)/pitch;
            for (bool direction:{false,true}) {
                I seed=clamp_site(I(direction ? std::ceil(gp):std::floor(gp)),channel[3],channel[4]-width(cell));
                ++stats[3];
                I near=empty.nearest(channel,width(cell),seed,direction);
                if (near==NO_LEFT || near==NO_RIGHT) continue;
                auto gap=empty.window(channel,width(cell),near);
                std::vector<I> candidates{near};
                if (gap.second-gap.first>=2*max_spacing)
                    candidates.push_back(clamp_site(I(std::lround(gp)),gap.first+max_spacing,gap.second-max_spacing));
                for (I x:candidates) if (distance(cell,x,channel[0])<movement[cell]) {
                    double value=cost(x,channel[0]);
                    if (value<best_cost-1e-7) { best_cost=value;best_x=x;best_row=channel[0];best_channel=option.second; }
                }
            }
        }
        if (best_x!=old_x || best_row!=old_row) {
            ++stats[4];stats[9]+=best_row!=old_row;
            output[4*cell]=best_x;output[4*cell+1]=best_row;output[4*cell+2]=best_channel;output[4*cell+3]=-1;
        }
        empty.occupy(channels+9*best_channel,best_x,width(cell));
        for (I row=best_row;row<best_row+height(cell);++row) occupants[row].insert({best_x,cell});
    }
    stats[14]=elapsed(started);
    for (I cell=0;cell<n;++cell) {
        L d=distance(cell,output[4*cell],output[4*cell+1]);
        stats[6]+=d;stats[8]=std::max(stats[8],double(d));stats[11]+=d>maximum_rows*row_height;
    }
}
