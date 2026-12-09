/* Cooperative priority scheduler: one host thread per guest thread, only one runs at a time. */
#include "sched.h"
#include <windows.h>

Thr* g_cur;
static Thr* g_all[64]; static int g_n;
static LARGE_INTEGER g_freq, g_t0;

u64 now_us(void){ LARGE_INTEGER t; QueryPerformanceCounter(&t); return (u64)((t.QuadPart-g_t0.QuadPart)*1000000ULL/g_freq.QuadPart); }

typedef struct Ev { u64 due; EvFn fn; void* arg; struct Ev* next; } Ev;
static Ev* g_ev;
void ev_add(u64 delay_us, EvFn fn, void* arg){
  Ev* e=malloc(sizeof(Ev)); e->due=now_us()+delay_us; e->fn=fn; e->arg=arg;
  Ev**pp=&g_ev; while(*pp && (*pp)->due<=e->due) pp=&(*pp)->next; e->next=*pp; *pp=e;
}
static int pump_events(void){
  int n=0; u64 t=now_us();
  while(g_ev && g_ev->due<=t){ Ev*e=g_ev; g_ev=e->next; e->fn(e->arg); free(e); n++; }
  return n;
}
void sched_init(void){
  QueryPerformanceFrequency(&g_freq); QueryPerformanceCounter(&g_t0);
  Thr* m=calloc(1,sizeof(Thr)); m->ev=CreateEventA(0,0,0,0); m->state=1; m->pri=100; strcpy(m->name,"main"); m->alloc=0xf;
  g_all[g_n++]=m; g_cur=m;
}
Thr* thr_by_item(int item){ for(int i=0;i<g_n;i++) if(g_all[i]->item==item) return g_all[i]; return 0; }

static Thr* pick(void){
  Thr* best=0;
  for(int i=0;i<g_n;i++){ Thr*t=g_all[i]; if(t->state==0 || t->state==1){ if(!best || t->pri>best->pri) best=t; } }
  return best;
}
static void switch_to(Thr* n){
  Thr* me=g_cur;
  if(n==me){ me->state=1; return; }
  g_cur=n; n->state=1;
  SetEvent(n->ev);
  if(me->state!=3) WaitForSingleObject(me->ev,INFINITE);
}
void sched(void){
  for(;;){
    pump_events();
    Thr* b=pick();
    if(b){ switch_to(b); return; }
    if(!g_ev){ fprintf(stderr,"[sched] deadlock: all threads blocked, no events\n"); for(int i=0;i<g_n;i++) fprintf(stderr,"  %s state=%d waitbits=%x sigs=%x waitio=%x\n",g_all[i]->name,g_all[i]->state,g_all[i]->waitbits,g_all[i]->sigs,g_all[i]->waitio); fflush(stderr); exit(6); }
    u64 t=now_us(); if(g_ev->due>t){ u64 d=g_ev->due-t; if(d>1000) Sleep((DWORD)(d/1000)); else Sleep(0); }
  }
}
void thr_yield(void){
  /* give CPU to other ready thread of >= priority; round robin among equals */
  Thr* me=g_cur; me->state=0;
  Thr* best=0; int start=0; for(int i=0;i<g_n;i++) if(g_all[i]==me) start=i;
  for(int k=1;k<=g_n;k++){ Thr*t=g_all[(start+k)%g_n]; if((t->state==0||t->state==1) && t->pri>=me->pri){ if(!best||t->pri>best->pri) best=t; } }
  pump_events();
  if(best && best!=me) switch_to(best); else me->state=1;
}
void thr_signal(Thr* t,u32 bits){
  t->sigs|=bits;
  if(t->state==2 && (t->sigs & t->waitbits)) t->state=0;
  if(t!=g_cur && t->state==0 && t->pri>g_cur->pri){ g_cur->state=0; sched(); }
}
u32 thr_wait(u32 mask){
  Thr*me=g_cur;
  for(;;){
    u32 r=me->sigs&mask;
    if(r){ me->sigs&=~r; return r; }
    me->waitbits=mask; me->state=2; sched();
  }
}
void thr_wake_io(int ior){
  for(int i=0;i<g_n;i++){ Thr*t=g_all[i]; if(t->state==2 && t->waitio==ior){ t->waitio=0; t->state=0; } }
}

typedef struct { Thr* t; } StartArg;
static DWORD WINAPI thr_main(LPVOID p){
  Thr* t=(Thr*)p;
  WaitForSingleObject(t->ev,INFINITE);
  extern void rt_call(Cpu*,u32);
  rt_call(&t->cpu,t->entry);
  t->state=3; sched();
  return 0;
}
Thr* thr_create(const char*name,int pri,u32 entry,u32 sp,u32 out[1],u32 stacklo){
  Thr* t=calloc(1,sizeof(Thr)); t->ev=CreateEventA(0,0,0,0); t->state=0; t->pri=pri; t->entry=entry; t->alloc=0xf; t->stacklo=stacklo;
  strncpy(t->name,name?name:"thread",39);
  t->cpu.r[13]=sp; t->cpu.r[9]=KB_ADDR; t->cpu.r[10]=stacklo+0x800; t->cpu.r[14]=0xFFFF0000u;
  g_all[g_n++]=t;
  CreateThread(0,64*1024*1024,thr_main,t,STACK_SIZE_PARAM_IS_A_RESERVATION,0);
  return t;
}

/* debug: print all guest threads (state, wait bits, signals, pc of caller) */
void sched_dump(void){
  for(int i=0;i<g_n;i++){ Thr*t=g_all[i]; fprintf(stderr,"[thr] %-16s pri=%d state=%d waitbits=%x sigs=%x waitio=%x lr=%x pc?=%x\n",t->name,t->pri,t->state,t->waitbits,t->sigs,t->waitio,t->cpu.r[14],t->cpu.r[15]); }
}

const char* sched_cur_name(void){ return g_cur? g_cur->name : "(none)"; }
