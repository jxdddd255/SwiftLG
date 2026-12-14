#pragma once
// Every row, swap and mirror draws its edge types from these pairs.
// The LEF spacing table may also describe unused library cell classes.
inline bool active_spacing(int n,const int *pairs,int count,const int *spacing) {
    std::vector<unsigned char> present(count);
    for(int k=0;k<2*n;k++)present[pairs[k]]=1;
    for(int a=0;a<count;++a)if(present[a])
        for(int b=0;b<count;++b)if(present[b] && spacing[a*count+b]>0)return true;
    return false;
}
