#pragma once
// Enumerate bottom rows by actual GP distance. The visitor may lower the
// exclusive distance bound while scanning. Equal distances prefer lower rows.
template<class Visit>
inline void near_rows(I rows,I height,L gy,L pitch,const L &bound,Visit visit) {
    I up=std::max(0,std::min(I(std::ceil(double(gy)/pitch)),rows-height+1)),down=up-1;
    while (down>=0 || up<=rows-height) {
        const bool below=up>rows-height || (down>=0 && gy-down*pitch<=up*pitch-gy);
        const I row=below?down--:up++;
        const L dy=std::abs(gy-row*pitch);
        if (dy>=bound) break;
        visit(row,dy);
    }
}

constexpr I max_blockers=5;
inline bool can_yield(I target_height,I blocker_height) {
    return target_height>1 || blocker_height==1;
}
inline void contact_sites(I x,I w,I left,I right,std::vector<I> &edges) {
    std::sort(edges.begin(),edges.end());
    edges.erase(std::unique(edges.begin(),edges.end()),edges.end());
    edges.erase(std::remove_if(edges.begin(),edges.end(),[&](I u){
        return u<left || u+w>right || u==x;
    }),edges.end());
    edges.insert(edges.begin(),x);
}

// Channels in a row are ordered by (fence, left). Visit the two monotone
// sides of the GP projection independently. Only a distance bound stops a side.
template<class Visit>
inline void near_bands(const std::vector<I>& ids,const I *channels,I region,
                       I width,I gp,I skip,Visit visit) {
    auto offer=[&](I id){
        const I *c=channels+9*id;
        if(c[2]!=region) return false;
        if(id==skip || c[4]-c[3]<width) return true;
        return visit(id,c,std::max(c[3],std::min(gp,c[4]-width)));
    };
    if(ids.size()==1) {offer(ids.front());return;}
    auto mid=std::upper_bound(ids.begin(),ids.end(),gp,[&](I x,I id) {
        const I *c=channels+9*id;
        return region<c[2] || (region==c[2] && x<c[3]);
    });
    for(auto it=mid;it!=ids.begin();) if(!offer(*--it)) break;
    for(auto it=mid;it!=ids.end();++it) if(!offer(*it)) break;
}

// One order-preserving insertion. For each side, read neighbors from the cut
// outwards. The caller supplies either an ordered chain or an occupancy grid.
// The only optional displacement beyond contact is for a blocked pin.
template<class Coord,class Next,class Place>
inline bool insert_cut(Coord left,Coord right,Next next,Place place) {
    for(I dir:{-1,1}) {
        Coord wall=dir<0?left:right,old,width;
        I j;
        while(next(dir,wall,j,old,width)) {
            Coord x=dir<0?std::min(old,wall-width):std::max(old,wall);
            if(!place(j,dir,x)) return false;
            wall=dir<0?x:x+width;
        }
    }
    return true;
}

template<class At,class Left,class Width,class Place>
inline bool insert_row(I x,I w,I cut,I ignored,At cell_at,Left left,Width width,Place place) {
    I lo=cut-1,hi=cut;
    return insert_cut(x,x+w,[&](I dir,I wall,I &j,I &old,I &span) {
        I &k=dir<0?lo:hi;
        while(dir<0?k>=wall:k<wall) {
            j=cell_at(k);
            if(j<0 || j==ignored) {k+=dir;continue;}
            old=left(j);
            span=width(j);
            k=dir<0?old-1:old+span;
            return true;
        }
        return false;
    },place);
}

inline I center_cut(I x,I width,I left,I right) {
    return left+right<2*x+width?right:left;
}

// Lift the distinct blockers before reserving the new footprint. The caller
// owns a trial checkpoint and rolls back whenever a placement fails.
template<class Move,class Priority,class Lift,class Put,class Fill>
inline bool rehome_group(Move target,std::vector<I>& blockers,
                         Priority priority,Lift lift,Put put,Fill fill) {
    std::sort(blockers.begin(),blockers.end(),[&](I a,I b){
        const auto wa=priority(a),wb=priority(b);
        return wa!=wb?wa>wb:a<b;
    });
    for(I j:blockers) lift(j);
    put(target);
    for(I j:blockers) if(!fill(j)) return false;
    return true;
}

// Swap two occupied slots. When their widths differ the receiver can align
// either edge; project the incoming GP into that interval on BOTH sides.
// Equal widths leave just one pair of positions, including equal-size blocks.
template<class Coord>
inline std::pair<Coord,Coord> exchange_slots(Coord xa,Coord xb,Coord ga,Coord gb,Coord width_delta) {
    const Coord left=std::min(Coord(0),width_delta);
    const Coord right=std::max(Coord(0),width_delta);
    return {std::max(xb+left,std::min(ga,xb+right)),
            std::max(xa-right,std::min(gb,xa-left))};
}

// A row provides a gap [x,x+w). Each neighbor may slide toward its GP
// within that gap. The next neighbor can use only the sites just released.
template<class At,class Width,class Accept>
inline void slide_into_gap(I x,I w,At at,Width width,Accept accept) {
    I remaining=w;
    for(I side:{-1,1}) {
        I cursor=side<0?x-1:x+w,slack=remaining;
        for(I k=0;k<6 && slack>0;++k) {
            const I j=at(cursor);
            if(j<0) break;
            const I shift=accept(j,-side,slack);
            if(shift<=0) break;
            if(!k) remaining-=shift;
            slack=shift;
            cursor+=side*width(j);
        }
    }
}
