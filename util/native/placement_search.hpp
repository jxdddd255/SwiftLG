#pragma once
#include <iterator>
#include "search_order.hpp"
inline I clamp_site(I value,I lower,I upper) {return std::min(std::max(value,lower),upper);}
const I NO_LEFT=std::numeric_limits<I>::min(),NO_RIGHT=std::numeric_limits<I>::max();
struct EmptyIntervals {
    // Sorted, disjoint free intervals. Split or merge at an already located
    // interval instead of deleting and re-searching for two tree nodes.
    using Gap=std::pair<I,I>;
    std::vector<std::vector<Gap>> spans;
    EmptyIntervals(const I *strips,I count):spans(count) {
        for(I j=0;j<count;++j) spans[j].emplace_back(strips[3*j+1],strips[3*j+2]);
    }
    void occupy(const I *channel,I x,I width) {
        for (I k=0;k<channel[1];++k) {
            auto &line=spans[channel[5+k]];
            auto at=std::prev(std::upper_bound(line.begin(),line.end(),Gap{x,NO_RIGHT}));
            const I right=at->second;
            if (at->first<x) {
                at->second=x;
                if (x+width<right) line.emplace(at+1,x+width,right);
            } else if (x+width<right) at->first=x+width;
            else line.erase(at);
        }
    }
    void release(const I *channel,I x,I width) {
        for (I k=0;k<channel[1];++k) {
            auto &line=spans[channel[5+k]];
            auto next=std::lower_bound(line.begin(),line.end(),Gap{x,NO_LEFT});
            bool right=next!=line.end() && next->first==x+width;
            if (next!=line.begin() && (next-1)->second==x) {
                (next-1)->second=right?next->second:x+width;
                if (right) line.erase(next);
            } else if (right) next->first=x;
            else line.emplace(next,x,x+width);
        }
    }
    I nearest(const I *channel,I width,I x,bool search_right,I lo,I hi) const {
        while (lo<=x && x<=hi) {
            I previous=x;
            for (I k=0;k<channel[1];++k) {
                const auto &line=spans[channel[5+k]];
                auto at=std::upper_bound(line.begin(),line.end(),Gap{x,NO_RIGHT});
                if (search_right) {
                    if (at!=line.begin() && std::prev(at)->second>=x+width) continue;
                    while (at!=line.end() && at->first<=hi && at->second-at->first<width) ++at;
                    if (at==line.end() || at->first>hi) return NO_RIGHT;
                    x=at->first;
                } else {
                    if (at==line.begin()) return NO_LEFT;
                    --at;
                    while (at->second-width>=lo && at->second-at->first<width) {
                        if (at==line.begin()) return NO_LEFT;
                        --at;
                    }
                    if (at->second-width<lo) return NO_LEFT;
                    x=std::min(x,at->second-width);
                }
            }
            if (x==previous || channel[1]==1) return x;
        }
        return search_right ? NO_RIGHT:NO_LEFT;
    }
};

// One board and one move generator for area packing and post-merge refinement.
// A trial changes free intervals only. The committed order stays available for
// scoring and for enumerating the next insertion, even if a blocker cannot fit.
struct Search {
    const I n,rows;
    const L ox,oy,pitch,rh;
    const I *index,*templates,*gp,*reference,*channels,*power,*orient,*flip;
    const double *weights;
    const L limit;
    EmptyIntervals space;
    std::vector<Change> pos;
    std::vector<std::set<std::pair<I,I>>> occupied;
    std::vector<std::vector<I>> bands;
    std::vector<I> anchors,blockers;
    std::vector<Change> plan,best,undo;
    L visits=0,gaps=0,attempts=0,complete=0,accepted=0,joint=0;

    Search(const L *shape,const I *idx,const I *tpl,const I *orig,const I *preferred,
           const I *strips,const I *ch,const I *pg,const I *ro,const I *fy,
           const double *wt,double maximum):
        n(shape[0]),rows(shape[2]),ox(shape[6]),oy(shape[7]),pitch(shape[8]),rh(shape[9]),
        index(idx),templates(tpl),gp(orig),reference(preferred),channels(ch),power(pg),
        orient(ro),flip(fy),weights(wt),limit(L(maximum*rh)),space(strips,shape[4]),
        pos(n,Change{-1,0,0,-1}),occupied(rows),bands(5*rows) {
        // channel_geometry emits each height and row in (region, left) order.
        for (I id=0;id<shape[3];++id) bands[ch[9*id+1]*rows+ch[9*id]].push_back(id);
    }
    I master(I i) const {return index[2*i];}
    I width(I i) const {return templates[3*master(i)];}
    I height(I i) const {return templates[3*master(i)+1];}
    I orientation(I i,I row) const {
        if (height(i)==1) return orient[row];
        return height(i)%2 && power[row]!=templates[3*master(i)+2] ? 1:0;
    }
    bool compatible(I i,const I *c) const {
        const I h=height(i);
        return c[1]==h && c[2]==index[2*i+1] && c[4]-c[3]>=width(i) &&
               (!(orientation(i,c[0])&1) || flip[master(i)]) &&
               (h%2 || power[c[0]]==templates[3*master(i)+2]);
    }
    L distance(I i,I x,I y) const {
        return std::abs(ox+x*pitch-gp[2*i])+std::abs(oy+y*rh-gp[2*i+1]);
    }
    L dist(Change p) const {return distance(p.id,p.x,p.y);}
    I seed(I i) const {return I(std::lround(double(gp[2*i]-ox)/pitch));}
    void reserve(Change p) {space.occupy(channels+9*p.cid,p.x,width(p.id));}
    void release(Change p) {space.release(channels+9*p.cid,p.x,width(p.id));}
    void mark(Change p,bool add) {
        for (I y=p.y;y<p.y+height(p.id);++y) {
            if (add) occupied[y].emplace(p.x,p.id);
            else occupied[y].erase({p.x,p.id});
        }
    }
    void install(Change p) {pos[p.id]=p;reserve(p);mark(p,true);}

    // Reference first, then rows by vertical distance. On each side of GP,
    // disjoint strips give monotone lower bounds. 'bound' can shrink in visit.
    template<class Visit>
    void scan(I i,const L &bound,Visit visit) const {
        const I w=width(i),h=height(i),region=index[2*i+1],ref=reference[i];
        const I sx=seed(i);
        auto offer=[&](I id,const I *c,I x) {
            if(!compatible(i,c)) return true;
            if(distance(i,x,c[0])>=bound) return false;
            visit(id,c,x);
            return true;
        };
        if(ref>=0) {
            const I *c=channels+9*ref;
            if(c[2]==region) offer(ref,c,clamp_site(sx,c[3],c[4]-w));
        }
        near_rows(rows,h,L(gp[2*i+1])-oy,rh,bound,[&](I row,L) {
            near_bands(bands[h*rows+row],channels,region,w,sx,ref,offer);
        });
    }
    Change nearest(I i,L bound,I start) {
        Change choice{i,0,0,-1};
        const I w=width(i);
        scan(i,bound,[&](I id,const I *c,I) {
            const L room=bound-1-std::abs(oy+c[0]*rh-gp[2*i+1]);
            const L gx=gp[2*i]-ox;
            const I lo=bound==INT64_MAX?c[3]:I(std::max<L>(c[3],L(std::ceil(double(gx-room)/pitch))));
            const I hi=bound==INT64_MAX?c[4]-w:I(std::min<L>(c[4]-w,L(std::floor(double(gx+room)/pitch))));
            const I x=clamp_site(start,lo,hi);
            if (lo > hi) return;
            // In a single physical row the predecessor and successor of x
            // share the same binary search. Keep the original left-first ties.
            if (c[1] == 1) {
                const auto &line = space.spans[c[5]];
                ++gaps;
                if (line.empty()) return;
                auto right = std::upper_bound(line.begin(), line.end(), EmptyIntervals::Gap{x, NO_RIGHT});
                auto consider = [&](I u) {
                    const L d = distance(i, u, c[0]);
                    if (d < bound) {choice = {i,u,c[0],id}; bound = d;}
                };
                for (auto left = right; left != line.begin();) {
                    --left;
                    if (left->second - w < lo) break;
                    if (left->first + w > left->second) continue;
                    const I u = std::min(x, left->second - w);
                    consider(u);
                    if (u == x) return;
                    break;
                }
                ++gaps;
                for (; right != line.end() && right->first <= hi; ++right) {
                    if (right->first + w <= right->second) {consider(right->first); break;}
                }
                return;
            }
            for (bool right:{false,true}) {
                ++gaps;
                const I u=space.nearest(c,w,x,right,lo,hi);
                if (u==NO_LEFT || u==NO_RIGHT) continue;
                const L d=distance(i,u,c[0]);
                if (d<bound) {choice={i,u,c[0],id};bound=d;}
                if (u==x) break;
            }
        });
        return choice;
    }

    template<class F>
    void intersect(Change t,F each) const {
        for (I y=t.y;y<t.y+height(t.id);++y) {
            const auto &line=occupied[y];
            auto p=line.lower_bound({t.x,-1});
            if (p!=line.begin()) --p;
            for (;p!=line.end() && p->first<t.x+width(t.id);++p)
                if (p->second!=t.id && p->first+width(p->second)>t.x)
                    if (!each(p->second)) return;
        }
    }

    // Keep the target in its trial position while finding real vacancies
    // for the blockers. Restore even a partly completed plan in reverse order.
    template<class Score>
    void relocate(Change t,L peak,Score &score) {
        blockers.clear();
        bool legal=true;
        intersect(t,[&](I j) {
            if (std::find(blockers.begin(),blockers.end(),j)!=blockers.end()) return true;
            if (blockers.size()==max_blockers || !can_yield(height(t.id),height(j))) return legal=false;
            blockers.push_back(j);
            return true;
        });
        if (!legal || blockers.empty()) return;
        ++attempts;
        plan.clear();
        auto put=[&](Change p){reserve(p);plan.push_back(p);};
        bool filled=rehome_group(t,blockers,
            [&](I j){return weights[height(j)];},
            [&](I j){release(pos[j]);},put,[&](I j){
                Change p=nearest(j,std::min(peak,limit)+1,seed(j));
                if(p.cid<0) return false;
                put(p);
                return true;
            });
        if(filled) {++complete;score();}
        for(auto it=plan.rbegin();it!=plan.rend();++it) release(*it);
        for(I j:blockers) reserve(pos[j]);
    }

    void collect_anchors(Change projection) {
        const I w=width(projection.id);
        const I *c=channels+9*projection.cid;
        anchors.clear();
        intersect(projection,[&](I j) {
            anchors.push_back(pos[j].x-w);
            anchors.push_back(pos[j].x+width(j));
            return true;
        });
        contact_sites(projection.x,w,c[3],c[4],anchors);
    }

    // All sweeps call this exact operation. The old position remains a valid
    // fallback. A group may compensate a costlier move by a larger net gain.
    template<class Score>
    bool improve(I i,L peak,Score score) {
        const Change old=pos[i];
        const bool missing=old.cid<0;
        L bound=missing?INT64_MAX:dist(old);
        if (!bound) return false;
        ++visits;
        if (!missing) release(old);
        best.clear();
        const Change gap=nearest(i,bound,seed(i));
        if (gap.cid>=0) {
            plan.assign(1,gap);
            score();
            if (missing) bound=dist(gap);
        }
        scan(i,bound,[&](I id,const I *c,I x) {
            collect_anchors({i,x,c[0],id});
            for (I u:anchors) {
                if (distance(i,u,c[0])<bound) relocate({i,u,c[0],id},peak,score);
            }
        });
        if (best.empty()) {if (!missing) reserve(old);return false;}
        for (auto p:best) {
            if (pos[p.id].cid<0) continue;
            mark(pos[p.id],false);
            if (p.id!=i) release(pos[p.id]);
        }
        for (auto p:best) install(p);
        ++accepted;
        joint+=best.size()>1;
        return true;
    }
};
