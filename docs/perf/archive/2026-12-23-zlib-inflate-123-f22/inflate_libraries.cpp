// Forza 2's inflate() itself, the same with Any360's inflate_fast, and host libraries behind the same calls.
#define NOMINMAX
#include <windows.h>
#include <chrono>
#include <string>
#include <map>
#include <immintrin.h>
#include "../timed_inflate.h"
#include "any360/sys/alloc_meter.h"
#include "any360/sys/png.h"
#define MINIZ_LITTLE_ENDIAN 1
#define MINIZ_SDL_NOUNUSED
#define MINIZ_USE_UNALIGNED_LOADS_AND_STORES 1
#define SDL_malloc malloc
#define SDL_free free
#define SDL_realloc realloc
#include "../miniz_scratch.h"
#define STBI_NO_STDIO
#define STB_IMAGE_IMPLEMENTATION
#include "F:/Any360/rexglue-sdk/src/thirdparty/stb/stb_image.h"

using namespace xdk_zlib123;
struct ZS { const uint8_t* next_in; uint32_t avail_in; uint32_t total_in; uint8_t* next_out; uint32_t avail_out; uint32_t total_out; const char* msg; void* state; void* za; void* zf; void* op; int data_type; uint32_t adler; uint32_t reserved; };
static_assert(sizeof(ZS)==sizeof(mz_stream));
using InitF=int(*)(ZS*,int,const char*,int); using InfF=int(*)(ZS*,int); using OneF=int(*)(ZS*);
InitF dll_init; InfF dll_inflate; OneF dll_end, dll_reset;
struct Lib { const char* name; int which; };
uint64_t g_lib_count=0,g_lib_bytes=0;
void* CountAlloc(void*,uint32_t n,uint32_t k){ ++g_lib_count; g_lib_bytes+=uint64_t(n)*k; return malloc(size_t(n)*k); }
void CountFree(void*,void* p){ free(p); }
void* MzAlloc(void*,size_t n,size_t k){ ++g_lib_count; g_lib_bytes+=n*k; return malloc(n*k); }
int LInit(int w, ZS& z, int bits){ memset(&z,0,sizeof z); z.za=w==0?(void*)CountAlloc:(void*)MzAlloc; z.zf=(void*)CountFree; return w==0? dll_init(&z,bits,"1.2.3",sizeof(ZS)) : mz_inflateInit2((mz_stream*)&z,bits); }
int LInf(int w, ZS& z, int f){ return w==0? dll_inflate(&z,f) : mz_inflate((mz_stream*)&z,f); }
int LEnd(int w, ZS& z){ return w==0? dll_end(&z) : mz_inflateEnd((mz_stream*)&z); }

struct Diff { uint64_t streams=0, calls=0, ret=0, in=0, out=0, bytes=0, past=0, adler=0, adler_wrapped=0, dtype=0, msg=0, total=0; int shown=0; };
using ns_t=double; uint64_t g_ticks_in=0;
double Now(){ return std::chrono::duration<double,std::nano>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

void Equal(Side& own, int lib, const char* what, int way, bool corrupt){
  std::mt19937 rng(77+way); Diff d;
  static std::vector<uint8_t> hin(4<<20), hout(4<<20);
  for(int i=0;i<250;++i){
    const uint32_t size=1+rng()%(i%10?20000:150000);
    const auto tokens=i%3==0?RandomTokens(rng,1+size/30,rng()%101):Tokens(Text(rng,size));
    const auto plain=Expand(tokens); const bool raw=rng()%2;
    auto s=Deflate(tokens,rng,Blocks(rng()%5),rng()%2?16384:1+rng()%3000,!raw);
    if(corrupt) for(uint32_t k=1+rng()%3;k;--k) s[rng()%s.size()]^=uint8_t(1u<<(rng()%8));
    const uint32_t room=uint32_t(plain.size())+(way==0?300:way==4?0:300);
    memcpy(own.m.Host(kIn),s.data(),s.size()); memcpy(hin.data(),s.data(),s.size());
    memset(own.m.Host(kOut),0xA5,room+64); memset(hout.data(),0xA5,room+64);
    Stream o(own,false); o.Init(raw); ZS z; LInit(lib,z,raw?-15:15);
    const uint32_t ip=way==0||way==4?uint32_t(s.size()):1+rng()%5000, op=way==0?room:way==4?uint32_t(plain.size()):way==2?8:258+rng()%9000;
    const int flush=way==0||way==4?4:way==2?2:int(rng()%3);
    uint32_t given=0,got=0; int stuck=0; ++d.streams;
    z.next_in=hin.data(); o.Set(0,kIn);
    for(int c=0;c<200000;++c){
      if(o.Field(4)==0&&given<s.size()){ uint32_t p=std::min<uint32_t>(ip,uint32_t(s.size())-given); o.Set(0,kIn+given);o.Set(4,p); z.next_in=hin.data()+given; z.avail_in=p; given+=p; }
      const uint32_t r=std::min(op,room-got); o.Set(12,kOut+got);o.Set(16,r); z.next_out=hout.data()+got; z.avail_out=r;
      const uint32_t ib=o.Field(4);
      const int a=o.Inflate(flush), b=LInf(lib,z,flush); ++d.calls; bool bad=false;
      if(a!=b) ++d.ret,bad=true;
      if(o.Field(4)!=z.avail_in||o.Field(0)-kIn!=uint32_t(z.next_in-hin.data())) ++d.in,bad=true;
      if(o.Field(16)!=z.avail_out) ++d.out,bad=true;
      if(memcmp(own.m.Host(kOut+got),hout.data()+got,r-o.Field(16))) ++d.bytes,bad=true;
      else if(memcmp(own.m.Host(kOut),hout.data(),room+64)) ++d.past,bad=true;
      if(o.Field(8)!=z.total_in||o.Field(20)!=z.total_out) ++d.total;
      if(o.Field(48)!=z.adler){ ++d.adler; if(!raw) ++d.adler_wrapped; }
      if(o.Field(44)!=uint32_t(z.data_type)) ++d.dtype;
      { const uint32_t g=o.Field(24); const char* gm=g?(const char*)own.m.Host(g):""; if(strcmp(gm,z.msg?z.msg:"")) ++d.msg; }
      if(bad&&d.shown++<2) printf("    first: stream %d call %d raw %d flush %d in %u out %u: title ret %d in left %u out left %u; host ret %d %u %u\n",i,c,raw,flush,ib,r,a,o.Field(4),o.Field(16),b,z.avail_in,z.avail_out);
      if(bad) break;   // the two sides are no longer at the same place
      const uint32_t w=r-o.Field(16); got+=w; stuck=(w||ib!=o.Field(4))?0:stuck+1;
      if(a==1||(a!=0&&a!=-5)||way==0||way==4||stuck>2) break;
    }
    LEnd(lib,z);
  }
  static const char* ways[]={"one call, Z_FINISH","parts","8 bytes a call","-","one call, exact room"};
  printf("  %-12s %-22s %-9s: %llu streams, %llu calls; differ: return %llu, input used %llu, output count %llu, bytes %llu, past the output %llu | totals %llu, adler %llu (%llu with a header), data_type %llu, msg %llu\n",what,ways[way],corrupt?"corrupted":"valid",(unsigned long long)d.streams,(unsigned long long)d.calls,(unsigned long long)d.ret,(unsigned long long)d.in,(unsigned long long)d.out,(unsigned long long)d.bytes,(unsigned long long)d.past,(unsigned long long)d.total,(unsigned long long)d.adler,(unsigned long long)d.adler_wrapped,(unsigned long long)d.dtype,(unsigned long long)d.msg);
}

struct Item { std::vector<uint8_t> in; uint32_t out; };
struct Res { double ns=1e300; double allocs=0, bytes=0; };
int main(int argc,char** argv){
  HMODULE h=LoadLibraryA("C:/Program Files/Git/mingw64/bin/zlib1.dll");
  dll_init=(InitF)GetProcAddress(h,"inflateInit2_"); dll_inflate=(InfF)GetProcAddress(h,"inflate"); dll_end=(OneF)GetProcAddress(h,"inflateEnd"); dll_reset=(OneF)GetProcAddress(h,"inflateReset");
  Side own; if(!h||!own.Load(argv[1])) return printf("no image or dll\n"),1;
  if(argc<4){
    for(int lib=0;lib<2;++lib) for(int way:{0,4,1,2}) for(bool bad:{false,true}) Equal(own,lib,lib?"miniz 1.15":"zlib 1.3",way,bad);
    return 0;
  }
  std::vector<Item> all; { std::ifstream f(argv[2],std::ios::binary); uint32_t hd[2]; while(f.read((char*)hd,8)){ Item it; it.in.resize(hd[0]); it.out=hd[1]; f.read((char*)it.in.data(),hd[0]); if(it.out<kMost&&hd[0]<kMost) all.push_back(std::move(it)); } }
  const int runs=atoi(argv[3]); static std::vector<uint8_t> hout(kMost+64);
  struct Cl{const char* n;uint32_t lo,hi;}; 
  for(Cl c:{Cl{"under 4 KB",0,4096},Cl{"4 to 64 KB",4096,65536},Cl{"64 KB and more",65536,~0u}}) for(int way:{0,1,2}){
    if(way==2&&c.hi>65536) continue;
    std::vector<const Item*> items; double bytes=0; for(auto&i:all) if(i.out>=c.lo&&i.out<c.hi){ if(way&&bytes>2e6) break; items.push_back(&i),bytes+=i.out; }
    static const char* ways[]={"one call","4 KB of input a call","8 bytes of output a call"};
    printf("%s, %s: %zu streams, %.0f bytes, ns a byte (ns a stream)\n",c.n,ways[way],items.size(),bytes);
    static const char* names[]={"original","original + Any360 inflate_fast","zlib 1.3 (dll)","miniz 1.15","any360::sys::Inflate","stb_image"};
    Res res[6];
    for(int r=0;r<runs;++r) for(int k=0;k<6;++k){
      if(way&&k>3) continue;
      double t=0; const auto a0=any360::sys::ThreadAllocations(); any360::sys::AllocCounts spent{}; g_lib_count=g_lib_bytes=0;
      for(const Item* it:items){
        const uint32_t n=uint32_t(it->in.size());
        if(k<2){
          memcpy(own.m.Host(kIn),it->in.data(),n); Stream s(own,k==1); s.Init(true); s.Set(0,kIn); const double b=Now();
          if(way==0){ s.Set(4,n);s.Set(12,kOut);s.Set(16,it->out); if(s.Inflate(4)!=1&&s.Field(20)!=it->out) return printf("bad\n"),1; }
          else { uint32_t g=0,o=0; int e=0; while(!e||(e==-5&&o<it->out)){ if(!s.Field(4)&&g<n){uint32_t p=way==2?n:std::min(4096u,n-g); s.Set(0,kIn+g);s.Set(4,p);g+=p;} s.Set(12,kOut+o);s.Set(16,way==2?std::min(8u,it->out-o):it->out-o); e=s.Inflate(2); o=s.Field(12)-kOut; if(o>=it->out) break; } if(o!=it->out) return printf("bad parts\n"),1; }
          t+=Now()-b;
        } else if(k<4){
          const double b=Now(); ZS z; LInit(k-2,z,-15); z.next_in=it->in.data();
          if(way==0){ z.avail_in=n;z.next_out=hout.data();z.avail_out=it->out; LInf(k-2,z,4); if(z.total_out!=it->out) return printf("bad lib %d\n",k),1; }
          else { uint32_t g=0,o=0; int e=0; while(!e||(e==-5&&o<it->out)){ if(!z.avail_in&&g<n){uint32_t p=way==2?n:std::min(4096u,n-g); z.next_in=it->in.data()+g;z.avail_in=p;g+=p;} z.next_out=hout.data()+o;z.avail_out=way==2?std::min(8u,it->out-o):it->out-o; e=LInf(k-2,z,2); o=uint32_t(z.next_out-hout.data()); if(o>=it->out) break; } }
          LEnd(k-2,z); t+=Now()-b;
        } else if(k==4){ const double b=Now(); std::vector<uint8_t> v; v.reserve(it->out); if(!any360::sys::Inflate(it->in,v)||v.size()!=it->out) return printf("bad sys\n"),1; t+=Now()-b; }
        else { const double b=Now(); int g=stbi_zlib_decode_noheader_buffer((char*)hout.data(),int(it->out),(const char*)it->in.data(),int(n)); if(g!=int(it->out)) return printf("bad stb %d\n",g),1; t+=Now()-b; }
      }
      spent=any360::sys::ThreadAllocations()-a0; if(t<res[k].ns) res[k].ns=t; res[k].allocs=double(spent.count+g_lib_count)/items.size(); res[k].bytes=double(spent.bytes+g_lib_bytes)/items.size();
    }
    if(way!=2){ // the share of the bound stream inside inflate_fast
      static double tick=[]{ const double b=Now(); const uint64_t t=__rdtsc(); while(Now()-b<5e7){} const uint64_t e=__rdtsc()-t; return (Now()-b)/double(e); }();
      double all=0; xdk_zlib123::g_fast_ticks=0; const uint64_t calls=g_fast_calls; xdk_zlib123::g_fast_timed=true;
      for(const Item* it:items){ const uint32_t n=uint32_t(it->in.size()); memcpy(own.m.Host(kIn),it->in.data(),n); Stream s(own,true); s.Init(true); s.Set(0,kIn);s.Set(4,n);s.Set(12,kOut);s.Set(16,it->out); const uint64_t b=__rdtsc(); s.Inflate(4); all+=double(__rdtsc()-b); }
      xdk_zlib123::g_fast_timed=false;
      if(way==0) printf("  with Any360's: %.3f ns a byte in inflate_fast, %.3f outside it, %llu calls, %.0f ns a call\n",g_fast_ticks*tick/bytes,(all-g_fast_ticks)*tick/bytes,(unsigned long long)(g_fast_calls-calls),g_fast_ticks*tick/double(g_fast_calls-calls));
    }
    for(int k=0;k<6;++k) if(res[k].ns<1e299) printf("  %-32s %8.3f  (%10.0f)  %5.2fx  %.0f B in %.1f allocations a stream\n",names[k],res[k].ns/bytes,res[k].ns/items.size(),res[0].ns/res[k].ns,res[k].bytes,res[k].allocs);
  }
}
