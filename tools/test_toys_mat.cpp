// Host test Beta 1.0 UI4: scan matList geometry mobile.
// Bukti UI3 James: offset standar 80 num=0 mats=0 patched=0,
// neckgold terlayani RwTextureRead=16. Mirror scan kandidat:
// triple {mats,num,space} + material/tekstur valid + nama cocok.
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <set>
#include <string>
#include <vector>
#include <algorithm>
static int ScanPatch(char* geom, const std::set<std::string>& want, void* ours)
{
    struct Cand{size_t off;void** mats;int num;int score;};
    std::vector<Cand> cs;
    for(size_t off=0;off+sizeof(void*)+8<=256;off+=4){
        void** mats=nullptr;int num=0,space=0;
        memcpy(&mats,geom+off,sizeof(mats));
        memcpy(&num,geom+off+sizeof(void*),4);
        memcpy(&space,geom+off+sizeof(void*)+4,4);
        if(num<=0||num>512||space<num||space>4096||!mats)continue;
        int score=0;bool ok=true;
        for(int i=0;i<num;i++){
            void* mat=mats[i]; if(!mat){ok=false;break;}
            void* tex=nullptr;memcpy(&tex,mat,sizeof(tex));
            if(!tex){score++;continue;}
            char buf[33]={0};memcpy(buf,(char*)tex+40,32);
            if(want.count(buf))score+=4;else if(buf[0])score++;else{ok=false;break;}
        }
        if(ok&&score>0)cs.push_back({off,mats,num,score});
    }
    if(cs.empty())return -1;
    std::sort(cs.begin(),cs.end(),[](auto&a,auto&b){return a.score>b.score;});
    if(cs.size()>1&&cs[0].score==cs[1].score)return -2;
    int patched=0;
    for(int i=0;i<cs[0].num;i++){
        void* tex=nullptr;memcpy(&tex,cs[0].mats[i],sizeof(tex));
        if(!tex||tex!=ours){memcpy(cs[0].mats[i],&ours,sizeof(ours));patched++;}
    }
    return patched;
}
int main(){
    alignas(8) char geom[256]={0};
    alignas(8) char mat0[64]={0},mat1[64]={0};
    alignas(8) char stock[96]={0}; strcpy(stock+40,"neckgold_neckgold");
    void* mats[2]={mat0,mat1}; void* stockp=stock; memcpy(mat1,&stockp,sizeof(stockp));
    // layout mobile bukan 80/136: taruh di 96
    void** mp=mats;int num=2,space=2;
    memcpy(geom+96,&mp,sizeof(mp));memcpy(geom+96+sizeof(void*),&num,4);memcpy(geom+96+sizeof(void*)+4,&space,4);
    alignas(8) char oursTex[96]={0};void* ours=oursTex;
    std::set<std::string> want={"neckgold_neckgold"};
    assert(ScanPatch(geom,want,ours)==2);
    void*t0;memcpy(&t0,mat0,sizeof(t0));assert(t0==ours);
    // kandidat rusak ditolak
    alignas(8) char bad[256]={0};int badnum=9999;memcpy(bad+96,&mp,sizeof(mp));memcpy(bad+96+sizeof(void*),&badnum,4);
    assert(ScanPatch(bad,want,ours)==-1);
    printf("test_toys_mat PASS\n");return 0;
}
