#include "rt.h"
#include <stdio.h>
#include <stdlib.h>
static void (*find(u32 a))(Cpu*){
  int lo=0,hi=g_nfunc-1;
  while(lo<=hi){ int m=(lo+hi)/2; if(g_functab[m].addr==a) return g_functab[m].fn; if(g_functab[m].addr<a) lo=m+1; else hi=m-1; }
  return 0;
}
void hle_call(Cpu*c,u32 idx);
void rt_call(Cpu*c,u32 t){
  if(t>=HLE_BASE){ hle_call(c,t-HLE_BASE); return; }
  void(*f)(Cpu*)=find(t); if(!f){ fprintf(stderr,"rt_call: unknown target %08x\n",t); exit(2);} f(c);
}
void rt_jump(Cpu*c,u32 t){ rt_call(c,t); }
void rt_unknown(Cpu*c,u32 a){ fprintf(stderr,"rt_unknown %08x\n",a); exit(2); }
void rt_undef(Cpu*c,u32 a){ fprintf(stderr,"rt_undef %08x\n",a); exit(2); }
u32 rt_mrs(Cpu*c){ return (c->N<<31)|(c->Z<<30)|(c->C<<29)|(c->V<<28)|0x10; }
void rt_msr(Cpu*c,u32 m,u32 v){ if(m&8){ c->N=v>>31; c->Z=(v>>30)&1; c->C=(v>>29)&1; c->V=(v>>28)&1; } }

#ifdef RT_TRACE
int g_trace_funcs; u32 g_watch_lo=1,g_watch_hi=0,g_lastfn;
void rt_watch(u32 a,u32 v){ fprintf(stderr,"[watch] write %08x = %08x in f_%x\n",a,v,g_lastfn); }
u32 g_fnregs;
void rt_enter(Cpu*c,u32 a){ g_lastfn=a; if(g_fnregs==a) fprintf(stderr,"  [enter f_%x] r0=%x r1=%x r2=%x r3=%x r4=%x r5=%x lr=%x sp=%x\n",a,c->r[0],c->r[1],c->r[2],c->r[3],c->r[4],c->r[5],c->r[14],c->r[13]); if(g_trace_funcs) fprintf(stderr,"  f_%x\n",a); }
#endif
