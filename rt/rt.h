#pragma once
#include <stdint.h>
#include <string.h>
typedef int16_t s16; typedef int8_t s8; typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef int32_t s32; typedef uint64_t u64; typedef int64_t s64;
typedef struct Cpu { u32 r[16]; u32 N,Z,C,V; void* thr; } Cpu;
typedef struct { u32 addr; void (*fn)(Cpu*); } FuncEnt;
extern const FuncEnt g_functab[]; extern const int g_nfunc;
#define MEM_SIZE 0x04000000u
extern u8* g_mem;
#define HLE_BASE 0xF0000000u
#ifdef RT_LE
static inline u32 bs32(u32 v){ return v; }
#else
static inline u32 bs32(u32 v){ return __builtin_bswap32(v); }
#endif
#ifdef RT_TEST
void test_wlog(u32 a,u32 sz,u32 v);
#define TLOG(a,sz,v) test_wlog(a,sz,v)
#elif defined(RT_TRACE)
extern u32 g_watch_lo,g_watch_hi,g_lastfn; void rt_watch(u32 a,u32 v);
#define TLOG(a,sz,v) do{ if((a)>=g_watch_lo && (a)<g_watch_hi) rt_watch(a,v); }while(0)
#else
#define TLOG(a,sz,v)
#endif
static inline u32 rd32(u32 a){ return bs32(*(u32*)(g_mem+(a&(MEM_SIZE-1)&~3u))); }
static inline u32 rdw(u32 a){ u32 v=rd32(a); u32 s=(a&3)*8; return s? (v>>s)|(v<<(32-s)) : v; }
static inline u32 rd8(u32 a){ return g_mem[a&(MEM_SIZE-1)]; }
static inline void wr32(u32 a,u32 v){ TLOG(a&~3u,4,v); *(u32*)(g_mem+(a&(MEM_SIZE-1)&~3u))=bs32(v); }
static inline void wr8(u32 a,u32 v){ TLOG(a,1,v&0xff); g_mem[a&(MEM_SIZE-1)]=(u8)v; }
static inline u32 ror32(u32 v,u32 n){ n&=31; return n?(v>>n)|(v<<(32-n)):v; }
static inline u32 rt_shift(int typ,u32 v,u32 amt,u32* carry){
  if(amt==0) return v;
  switch(typ){
  case 0: if(amt<32){ *carry=(v>>(32-amt))&1; return v<<amt;} *carry=(amt==32)?(v&1):0; return 0;
  case 1: if(amt<32){ *carry=(v>>(amt-1))&1; return v>>amt;} *carry=(amt==32)?(v>>31):0; return 0;
  case 2: if(amt<32){ *carry=(v>>(amt-1))&1; return (u32)((s32)v>>amt);} *carry=v>>31; return (u32)((s32)v>>31);
  default: amt&=31; if(!amt){ *carry=v>>31; return v;} *carry=(v>>(amt-1))&1; return ror32(v,amt);
  }
}
void rt_call(Cpu*c,u32 target);      /* indirect call (guest address, lr already set) */
void rt_jump(Cpu*c,u32 target);      /* indirect tail jump */
void rt_swi(Cpu*c,u32 num);
void rt_unknown(Cpu*c,u32 addr);
void rt_undef(Cpu*c,u32 addr);
u32  rt_mrs(Cpu*c);
void rt_msr(Cpu*c,u32 mask,u32 v);

#ifdef RT_TRACE
void rt_enter(Cpu*c,u32 a);
#define RT_ENTER(c,a) rt_enter(c,a)
#else
#define RT_ENTER(c,a)
#endif
