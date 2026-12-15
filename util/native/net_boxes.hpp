// Endpoints have a unique owner and are contiguous per signal net.
// Trial moves change only the touched terminals. A box needs a full scan
// only when a former extreme moves towards the interior.
struct Change { I id,x,y,cid; };
struct NetBoxes {
    struct XY { double x,y; };
    struct Box {
        double lx=1e30,ly=1e30,hx=-1e30,hy=-1e30;
        void add(XY p) {
            lx=std::min(lx,p.x); hx=std::max(hx,p.x);
            ly=std::min(ly,p.y); hy=std::max(hy,p.y);
        }
        double length() const { return lx>hx ? 0 : hx-lx+hy-ly; }
    };
    struct Net {
        Box current,trial;
        I begin=-1,end=0;
        bool touched=false,shrink=false;
    };
    std::vector<Net> nets;
    std::vector<I> offsets, endpoints;
    I degree(I id) const { return offsets[id+1]-offsets[id]; }
    std::vector<XY> current,trial;
    std::vector<I> touched;
    const double *pins;
    double gp=0, length=0;
    NetBoxes(I cells,const double *p,I count):offsets(cells+1),current(count),trial(count),pins(p) {
        if (!count) return;
        nets.resize(I(p[8*(count-1)])+1);
        for (I a=0;a<count;++a) {
            const double *q=p+8*a;
            auto &net=nets[I(q[0])];
            if (net.begin<0) net.begin=a;
            net.end=a+1;
            if (q[1]>=0) ++offsets[I(q[1])+1];
            current[a]=trial[a]={q[2],q[3]};
            net.current.add(current[a]);
        }
        for (I i=0;i<cells;i++) offsets[i+1]+=offsets[i];
        endpoints.resize(offsets.back());
        auto cursor=offsets;
        for (I a=0;a<count;++a) {
            const I i=I(p[8*a+1]);
            if (p[8*a+1]>=0) endpoints[cursor[i]++]=a;
        }
        for (auto &net:nets) gp+=net.current.length();
        length=gp;
    }
    struct Origin { I orientation; L x, y; };
    static XY project(const double *q, Origin p) {
        return {std::trunc(p.x + ((p.orientation & 2) ? q[6] - q[4] : q[4])),
                std::trunc(p.y + ((p.orientation & 1) ? q[7] - q[5] : q[5]))};
    }
    // Initialize a complete placement in net order. Each pin is read once,
    // and fixed terminals keep their input coordinates. Subsequent moves use
    // stage/finish to revisit only incident nets.
    template<class Locate>
    void initialize(Locate locate) {
        double delta = 0;
        for (auto &net : nets) {
            if (net.begin < 0) continue;
            Box box;
            for (I a = net.begin; a < net.end; ++a) {
                const double *q = pins + 8*a;
                if (q[1] >= 0) current[a] = trial[a] = project(q, locate(I(q[1])));
                box.add(current[a]);
            }
            delta += box.length() - net.current.length();
            net.current = box;
        }
        length += delta;
    }
    void stage(I id,I orientation,L x,L y) {
        for (I j=offsets[id];j<offsets[id+1];++j) {
            const I a=endpoints[j];
            const double *q=pins+8*a;
            I k=I(q[0]);
            auto &net=nets[k];
            if (!net.touched) {
                touched.push_back(k);
                net.touched=true;
                net.trial=net.current;
            }
            const XY point = project(q, {orientation, x, y});
            const auto &b=net.current;
            const XY old=current[a];
            net.shrink |= (old.x==b.lx && point.x>old.x) || (old.x==b.hx && point.x<old.x) ||
                          (old.y==b.ly && point.y>old.y) || (old.y==b.hy && point.y<old.y);
            trial[a]=point;
            net.trial.add(point);
        }
    }
    double finish(const std::vector<Change> &changes,bool commit) {
        double delta=0;
        for (I k:touched) {
            auto &net=nets[k];
            if (net.shrink) {
                net.trial=Box{};
                for (I a=net.begin;a<net.end;++a) net.trial.add(trial[a]);
            }
            delta+=net.trial.length()-net.current.length();
            if (commit) net.current=net.trial;
            net.touched=net.shrink=false;
        }
        touched.clear();
        for (const auto &m:changes) for (I j=offsets[m.id];j<offsets[m.id+1];++j) {
            const I a=endpoints[j];
            if (commit) current[a]=trial[a];
            else trial[a]=current[a];
        }
        if (commit) length+=delta;
        return delta;
    }
};
