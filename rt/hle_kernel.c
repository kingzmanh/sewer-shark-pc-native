/* Kernel folio replacement: memory, lists, items, tasks, signals, msgports (single-thread first) */
#include "sched.h"
#include <stdarg.h>

extern int g_trace;
extern u32 gm_size(u32 q);
extern ItemEnt* item_ent(int item);
extern void hle_register(const HleEnt*,int);

/* ----- offsets in KernelBase / Task (see 3do/kernel.h, task.h) ----- */
#define KB_MEMFREELISTS 116
#define KB_CURRENTTASK  152
#define T_FREEMEMLISTS  168
#define T_SIGBITS       52
#define T_ALLOCSIGS     56

static u32 g_task;      /* current task struct */
static u32 g_memfreelists;

#define H(n) static void h_##n(Cpu*c)
#define A(i) ARG(c,i)

/* ---- lists (Amiga-style, see list.h) ---- */
static void l_init(u32 l){ wr32(l+20,l+24); wr32(l+24,0); wr32(l+28,l+20); }
H(InitList){ l_init(A(0)); }
static void n_remove(u32 n){ u32 nx=rd32(n), pv=rd32(n+4); wr32(pv,nx); wr32(nx+4,pv); }
H(RemNode){ n_remove(A(0)); }
static void l_addtail(u32 l,u32 n){ u32 last=rd32(l+28); wr32(n,l+24); wr32(n+4,last); wr32(last,n); wr32(l+28,n); }
static void l_addhead(u32 l,u32 n){ u32 first=rd32(l+20); wr32(n,first); wr32(n+4,l+20); wr32(first+4,n); wr32(l+20,n); }
H(AddTail){ l_addtail(A(0),A(1)); }
H(AddHead){ l_addhead(A(0),A(1)); }
H(RemHead){ u32 l=A(0); u32 n=rd32(l+20); if(!rd32(n)){ RET(c,0); return; } n_remove(n); RET(c,n); }
H(RemTail){ u32 l=A(0); u32 n=rd32(l+28); if(!rd32(n+4)){ RET(c,0); return; } n_remove(n); RET(c,n); }
/* TailInsertNode(l,n): insert by priority, after nodes of >= priority */
H(TailInsertNode){ u32 l=A(0),n=A(1); u8 pri=rd8(n+10); u32 p=rd32(l+20);
  while(rd32(p) && rd8(p+10)>=pri) p=rd32(p);
  /* insert before p */ u32 pv=rd32(p+4); wr32(n,p); wr32(n+4,pv); wr32(pv,n); wr32(p+4,n); }
H(InsertNodeFromHead){ u32 l=A(0),n=A(1); u8 pri=rd8(n+10); u32 p=rd32(l+20);
  while(rd32(p) && rd8(p+10)>pri) p=rd32(p);
  u32 pv=rd32(p+4); wr32(n,p); wr32(n+4,pv); wr32(pv,n); wr32(p+4,n); }
H(FindNamedNode){ u32 l=A(0); const char*nm=gstr(A(1)); u32 p=rd32(l+20);
  while(rd32(p)){ u32 np=rd32(p+16); if(np && !strcmp(gstr(np),nm)){ RET(c,p); return; } p=rd32(p); } RET(c,0); }

/* ---- memory ---- */
H(AllocMemFromMemLists){ u32 sz=A(1); RET(c,gm_alloc(sz?sz:4096,A(2))); }
H(FreeMemToMemLists){ gm_free(A(1)); }
H(AllocMemFromMemList){ RET(c,gm_alloc(A(1),A(2))); }
H(FreeMemToMemList){ gm_free(A(1)); }
H(memcpy){ u32 d=A(0),s=A(1),n=A(2); memmove(g_mem+(d&(MEM_SIZE-1)),g_mem+(s&(MEM_SIZE-1)),n); RET(c,d); }
H(memset){ u32 d=A(0),v=A(1),n=A(2); memset(g_mem+(d&(MEM_SIZE-1)),(int)v,n); RET(c,d); }
H(GetPageSize){ RET(c,(A(0)&0x10000)?2048:4096); }
H(GetMemAllocAlignment){ RET(c,16); }
H(GetMemTrackSize){ RET(c,gm_size(A(0))); }
H(IsMemWritable){ RET(c,1); }
H(IsRamAddr){ RET(c,1); }
H(ScavengeMem){ RET(c,0); }
H(externalSystemScavengeMem){ RET(c,0); }

/* ---- items ---- */
H(LookupItem){ RET(c,item_ptr(A(0))); }
H(CheckItem){ RET(c,item_ptr(A(0))?A(0):0); }
H(cstartup){ /* leaves r0/r1 as argc/argv */ }
H(ExitTask){ fprintf(stderr,"ExitTask(%d)\n",(int)A(0)); fflush(stderr); exit(0); }
H(stackoverflow){ fprintf(stderr,"stack overflow!\n"); exit(5); }
H(USec2Ticks){ RET(c,A(0)); }

/* ---- tags ---- */
H(FindTagArg){ /* FindTagArg(TagArg* list, uint32 tag) */
  u32 p=A(0), tag=A(1);
  while(p){ u32 t=rd32(p); if(t==0){ RET(c,0); return; } if(t==tag){ RET(c,p); return; } if(t==1){ p=rd32(p+4); continue; } if(t==2){ p+=8; continue; } p+=8; }
  RET(c,0); }

/* ---- printf-ish (kprintf) ---- */
static void gprintf_to(FILE*fo,Cpu*c,u32 fmt,int argi){
  const char*f=gstr(fmt); char spec[32];
  for(;*f;f++){
    if(*f!='%'){ fputc(*f,fo); continue; }
    int n=0; spec[n++]=*f++;
    while(*f && strchr("-+ #0123456789.l",*f) && n<30) spec[n++]=*f++;
    char t=*f; spec[n]=0;
    if(t=='%'){ fputc('%',fo); continue; }
    u32 v=A(argi++);
    char loc[40]; strcpy(loc,spec); int L=(int)strlen(loc); while(L&&loc[L-1]=='l') loc[--L]=0;
    char b[600];
    if(t=='s') { strcat(loc,"s"); snprintf(b,sizeof b,loc,gstr(v)); }
    else if(t=='c'){ strcat(loc,"c"); snprintf(b,sizeof b,loc,(int)v); }
    else if(t=='d'||t=='i'){ strcat(loc,"d"); snprintf(b,sizeof b,loc,(int)v); }
    else { char ts[2]={t,0}; strcat(loc,ts); snprintf(b,sizeof b,loc,v); }
    fputs(b,fo);
  }
}
H(kprintf){ if(getenv("HLE_KPRINTF")){ fputs("[kprintf] ",stderr); gprintf_to(stderr,c,A(0),1); fflush(stderr);} RET(c,0); }

H(GetSysErr){ char*b=(char*)(g_mem+(A(0)&(MEM_SIZE-1))); snprintf(b,(size_t)A(1),"3DO error %d",(int)A(2)); RET(c,0); }
static u32 g_mh[2];
H(FindMH){ u32 p=A(1)?A(1):A(0); u32 r=0; for(int k=0;k<2;k++) if(g_mh[k] && p>=rd32(g_mh[k]+44) && p<rd32(g_mh[k]+48)) r=g_mh[k]; RET(c,r?r:g_mh[0]); }
static const HleEnt tab[]={
 {"internalFindMH",h_FindMH},
 {"GetSysErr",h_GetSysErr},
 {"InitList",h_InitList},{"RemNode",h_RemNode},{"AddTail",h_AddTail},{"AddHead",h_AddHead},{"RemHead",h_RemHead},{"RemTail",h_RemTail},
 {"TailInsertNode",h_TailInsertNode},{"InsertNodeFromHead",h_InsertNodeFromHead},{"FindNamedNode",h_FindNamedNode},
 {"AllocMemFromMemLists",h_AllocMemFromMemLists},{"FreeMemToMemLists",h_FreeMemToMemLists},{"AllocMemFromMemList",h_AllocMemFromMemList},{"FreeMemToMemList",h_FreeMemToMemList},
 {"memcpy",h_memcpy},{"memset",h_memset},{"GetPageSize",h_GetPageSize},{"GetMemAllocAlignment",h_GetMemAllocAlignment},{"GetMemTrackSize",h_GetMemTrackSize},
 {"IsMemWritable",h_IsMemWritable},{"IsRamAddr",h_IsRamAddr},{"ScavengeMem",h_ScavengeMem},
 {"LookupItem",h_LookupItem},{"CheckItem",h_CheckItem},{"cstartup",h_cstartup},{"ExitTask",h_ExitTask},{"stackoverflow",h_stackoverflow},
 {"USec2Ticks",h_USec2Ticks},{"FindTagArg",h_FindTagArg},{"kprintf",h_kprintf},
};

void hle_kernel_init(void){
  hle_register(tab,sizeof tab/sizeof tab[0]);
  u32 kb=folio_create(F_KERNEL,"kernel",45);
  /* lists */
  g_memfreelists=g_alloc(64,16); l_init(g_memfreelists);
  wr32(kb+KB_MEMFREELISTS,g_memfreelists);
  { /* memory headers: DRAM 1MB free + VRAM 1MB free (used by availMem loops reading kb_MemHdrList directly) */
    u32 lst=g_alloc(64,16); l_init(lst); wr32(kb+120,lst);
    for(int k=0;k<2;k++){ u32 mh=g_alloc(64,16); u32 bits=g_alloc(64,16);
      for(int i=0;i<16;i++) wr32(bits+4*i,0xffffffff);
      wr8(mh+8,1); wr8(mh+9,3);
      wr32(mh+20, k==0 ? (0x80000|0x20000|0x40000|0x100000|0x200000) : (0x10000|0x20000|0x40000|0x100000|0x200000|0x10000000));
      wr32(mh+24,4096); wr32(mh+28,0xfff); wr32(mh+32,2048); wr32(mh+36,0x7ff); wr32(mh+40,bits);
      wr32(mh+44,k==0?0x100000:0x3000000); wr32(mh+48,k==0?0x3a00000:0x3100000); wr8(mh+52,k==0?8:16); wr8(mh+53,12); wr8(mh+54,11);
      g_mh[k]=mh; l_addtail(lst,mh); }
  }
  /* main task */
  g_task=TASK_AREA; wr8(g_task+8,1); wr8(g_task+9,5); wr32(g_task+12,0x400);
  int ti=item_new(5,g_task,"Sewer Shark"); wr32(g_task+24,ti);
  wr32(g_task+T_FREEMEMLISTS,g_memfreelists);
  wr32(kb+KB_CURRENTTASK,g_task);
  extern void sched_init(void); sched_init(); g_cur->item=ti; g_cur->task=g_task; item_ent(ti)->obj=g_cur;
  extern void hle_kobj_init(void); hle_kobj_init();
  extern void hle_dev_init(void); hle_dev_init();
  extern void hle_gfx_init(void); hle_gfx_init();
  extern void hle_audio_init(void); hle_audio_init();
  extern void hle_math_init(void); hle_math_init();
  extern void hle_input_init(void); hle_input_init();
  extern void video_init(void); video_init();
}
