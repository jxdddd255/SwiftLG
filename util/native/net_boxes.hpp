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
    std::vector<std::vector<I>> owned;
    std::vector<XY> current,trial;
    std::vector<I> touched;
    const double *pins;
    double gp=0, length=0;
    NetBoxes(I cells,const double *p,I count):owned(cells),current(count),trial(count),pins(p) {
        if (!count) return;
        nets.resize(I(p[8*(count-1)])+1);
        for (I a=0;a<count;++a) {
            const double *q=p+8*a;
            auto &net=nets[I(q[0])];
            if (net.begin<0) net.begin=a;
            net.end=a+1;
            if (q[1]>=0) owned[I(q[1])].push_back(a);
            current[a]=trial[a]={q[2],q[3]};
            net.current.add(current[a]);
        }
        for (auto &net:nets) gp+=net.current.length();
        length=gp;
    }
    void stage(I id,I orientation,L x,L y) {
        for (I a:owned[id]) {
            const double *q=pins+8*a;
            I k=I(q[0]);
            auto &net=nets[k];
            if (!net.touched) {
                touched.push_back(k);
                net.touched=true;
                net.trial=net.current;
            }
            const XY point={std::trunc(x+((orientation&2)?q[6]-q[4]:q[4])),
                            std::trunc(y+((orientation&1)?q[7]-q[5]:q[5]))};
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
        for (const auto &m:changes) for (I a:owned[m.id]) {
            if (commit) current[a]=trial[a];
            else trial[a]=current[a];
        }
        if (commit) length+=delta;
        return delta;
    }
};
