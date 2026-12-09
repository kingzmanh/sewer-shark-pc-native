/* 3DO Portfolio OS replacement: core (memory, items, folios, boot) */
#include "hle.h"
#include "info.h"
#include "hle_names.h"
#include <stdarg.h>
#include <windows.h>
#include <commdlg.h>

extern void f_100(Cpu*);
int g_trace = 0;

/* ---------- guest heap ---------- */
static u32 g_brk = HEAP_BASE;
u32 g_alloc(u32 size, u32 align){
  if(align<8) align=8;
  g_brk=(g_brk+align-1)&~(align-1);
  u32 p=g_brk; g_brk+=(size+7)&~7u;
  if(g_brk>HEAP_END){ fprintf(stderr,"guest heap exhausted\n"); exit(3);}
  return p;
}
/* free-list allocator: block header 16 bytes {size, magic} before the pointer */
typedef struct FB { u32 addr, size; struct FB* next; } FB;
static FB* g_free;
u32 gm_alloc(u32 size, u32 type){
  u32 align=16;
  if(type & 0x01000000u) align=2048;                       /* INPAGE etc */
  if(type & 0x02000000u) align=2048;
  if(type & 0x04000000u) align=4096;
  u32 need=((size+15)&~15u);
  u32 p=0;
  for(FB**pp=&g_free;*pp;pp=&(*pp)->next){
    FB*b=*pp; if(b->size>=need+16 && ((b->addr+16)&(align-1))==0){ p=b->addr; if(b->size-need-16>=32){ b->addr+=need+16; b->size-=need+16; } else *pp=b->next; break; }
  }
  if(!p){ p=g_alloc(need+16+align, 16); p=((p+16+align-1)&~(align-1))-16; }
  wr32(p,need); wr32(p+4,0xA110CA7E);
  u32 q=p+16;
  if(getenv("HLE_ALLOC")) fprintf(stderr,"[alloc] %x size=%u type=%x\n",q,size,type);
  if(type&0x100u) memset(g_mem+q,(u8)(type&0xff),need); else if(type & 0x400000u) memset(g_mem+q,0,need);
  return q;
}
u32 gm_size(u32 q){ return rd32(q-16); }
void gm_free(u32 q){
  if(!q) return;
  if(getenv("HLE_ALLOC")) fprintf(stderr,"[free] %x\n",q);
  u32 p=q-16; if(rd32(p+4)!=0xA110CA7E){ fprintf(stderr,"gm_free: bad block %08x\n",q); return; }
  FB*b=malloc(sizeof(FB)); b->addr=p; b->size=rd32(p)+16; b->next=g_free; g_free=b; wr32(p+4,0xF4EEF4EE);
}
char* gstr(u32 a){ static char buf[8][512]; static int k; char*s=buf[k++&7]; int i=0; if(!a){strcpy(s,"(null)");return s;} while(i<510){ u8 ch=g_mem[(a+i)&(MEM_SIZE-1)]; if(!ch)break; s[i++]=ch;} s[i]=0; return s; }
void gput_str(u32 a,const char*s){ do wr8(a++,*s); while(*s++); }

/* ---------- items ---------- */
ItemEnt g_items[4096];
int item_new(int type,u32 ptr,const char*name){
  for(int i=1;i<4096;i++) if(!g_items[i].used){
    g_items[i].used=1; g_items[i].type=type; g_items[i].ptr=ptr; g_items[i].open=0; g_items[i].owner=0;
    strncpy(g_items[i].name,name?name:"",39); g_items[i].name[39]=0;
    return 0x100+i*3;                        /* item numbers: never 0, spread out */
  }
  fprintf(stderr,"item table full\n"); exit(3);
}
static ItemEnt* item_get(int item){ int i=(item-0x100); if(i<=0||i%3) return 0; i/=3; if(i<1||i>=4096||!g_items[i].used) return 0; return &g_items[i]; }
u32 item_ptr(int item){ ItemEnt*e=item_get(item); return e?e->ptr:0; }
ItemEnt* item_ent(int item){ return item_get(item); }

/* ---------- folios ---------- */
const char* g_folio_names[F_MAXF]={"kernel","graphics","audio","operamath","file"};
const char* hle_name(int folio,int k){
  static char tmp[F_MAXF][256][40];
  if(folio==F_KERNEL){ if(k<80 && g_kernel_user[k]) return g_kernel_user[k]; }
  if(folio>0 && k<128 && g_vec_names[folio][k]) return g_vec_names[folio][k];
  if(k<256){ snprintf(tmp[folio][k],40,"%s.vec%d",g_folio_names[folio],k); return tmp[folio][k]; }
  return "?";
}
/* creates folio struct with nvec user vectors below it; returns item number; vectors point to HLE stubs */
static u32 folio_ptr[F_MAXF]; static int folio_item[F_MAXF];
u32 folio_base(int f){ return folio_ptr[f]; }
u32 folio_create(int fid,const char*name,int nvec){
  u32 base = fid==F_KERNEL ? KB_ADDR : FOLIO_AREA+0x1000*fid+0x400;
  for(int k=1;k<=nvec;k++) wr32(base-4*k, HLE_BASE+HLE_ID(fid,k));
  wr32(base+20-0,0);
  u32 name_p = g_alloc(strlen(name)+1,4); gput_str(name_p,name);
  wr32(base+16,name_p);          /* n_Name */
  wr8(base+8,1); wr8(base+9,4);  /* kernel node, folio */
  wr32(base+12,0x160);           /* size */
  wr8(base+0x24+5, 0); wr8(base+0x24+6,(u8)nvec);
  int it=item_new(4,base,name); wr32(base+24,it);
  folio_ptr[fid]=base; folio_item[fid]=it;
  return base;
}

/* ---------- HLE registry ---------- */
#define MAXH 1024
static HleEnt hle_tab[MAXH]; static int hle_n;
void hle_register(const HleEnt* e,int n){ for(int i=0;i<n;i++) hle_tab[hle_n++]=e[i]; }
HleFn hle_find(const char*name){ for(int i=0;i<hle_n;i++) if(!strcmp(hle_tab[i].name,name)) return hle_tab[i].fn; return 0; }
extern void hle_kernel_init(void); extern void hle_audio_init(void); extern void hle_gfx_init(void);

static void unimpl(Cpu*c,const char*what){
  static char seen[512][48]; static int ns;
  extern int rt_headless(void); if(getenv("HLE_LENIENT")||!rt_headless()){
    for(int i=0;i<ns;i++) if(!strcmp(seen[i],what)){ c->r[0]=0; return; }
    if(ns<512){ strncpy(seen[ns++],what,47); }
    fprintf(stderr,"[lenient] %s(%x,%x,%x,%x) lr=%x -> 0\n",what,c->r[0],c->r[1],c->r[2],c->r[3],c->r[14]); c->r[0]=0; return;
  }
  fprintf(stderr,"\n[HLE] UNIMPLEMENTED %s  r0=%08x r1=%08x r2=%08x r3=%08x sp=%08x lr=%08x\n",what,c->r[0],c->r[1],c->r[2],c->r[3],c->r[13],c->r[14]);
  fflush(stderr); exit(4);
}
void hle_call(Cpu*c,u32 id){
  int fol=id>>12, k=id&0xfff;
  const char* nm=hle_name(fol,k);
  HleFn f=hle_find(nm);
  if(g_trace) fprintf(stderr,"[hle] %s(%x,%x,%x,%x) lr=%x\n",nm,c->r[0],c->r[1],c->r[2],c->r[3],c->r[14]);
  if(!f){ unimpl(c,nm); return; }
  u32 sv9=c->r[9]; f(c); (void)sv9;
}
void rt_swi(Cpu*c,u32 num){
  const char*nm=0; for(const SwiName*s=g_swinames;s->name;s++) if(s->num==num){nm=s->name;break;}
  char tmp[32]; if(!nm){ snprintf(tmp,32,"swi_%x",num); nm=tmp; }
  HleFn f=hle_find(nm);
  if(g_trace) fprintf(stderr,"[swi] %s(%x,%x,%x,%x) lr=%x\n",nm,c->r[0],c->r[1],c->r[2],c->r[3],c->r[14]);
  if(!f){ unimpl(c,nm); return; }
  f(c);
}

/* ---------- boot ---------- */
u8* g_mem;
int main(int argc,char**argv){
  { extern int boot_import(int,char**); int rc=boot_import(argc,argv); if(rc>=0) return rc; }
  extern void boot_log(void); boot_log(); char imgbuf[700]; char cfgdisc[700]; extern void boot_paths(int,char**,char*,char*); boot_paths(argc,argv,imgbuf,cfgdisc);
  const char* imgp = (argc>1 && argv[1][0] && strcmp(argv[1],"-"))? argv[1] : imgbuf;

  extern const char* g_datadir; extern int disc_init(const char*); if(argc>2) g_datadir=argv[2]; if(getenv("SS_DATA")) g_datadir=getenv("SS_DATA");
  if(getenv("HLE_TRACE")) g_trace=1;
#ifdef RT_TRACE
  { extern int g_trace_funcs; extern u32 g_watch_lo,g_watch_hi; if(getenv("FN_TRACE")) g_trace_funcs=1; { extern u32 g_fnregs; if(getenv("FN_REGS")) g_fnregs=strtoul(getenv("FN_REGS"),0,16); } if(getenv("WATCH")){ g_watch_lo=strtoul(getenv("WATCH"),0,16); g_watch_hi=g_watch_lo+(getenv("WATCHLEN")?strtoul(getenv("WATCHLEN"),0,16):4); } }
#endif
  g_mem=(u8*)calloc(1,MEM_SIZE);
  FILE*f=fopen(imgp,"rb"); if(!f){ fprintf(stderr,"cannot open %s\n",imgp); return 1; }
  fread(g_mem+IMG_LOAD,1,IMG_SIZE,f); fclose(f);
  /* zero-init area follows image: calloc'd already */
  { const char* dp=getenv("SS_DISC"); if(!dp && cfgdisc[0]) dp=cfgdisc; if(!dp && argc>2){ size_t L=strlen(argv[2]); if(L>4 && (!strcasecmp(argv[2]+L-4,".bin")||!strcasecmp(argv[2]+L-4,".cue"))) dp=argv[2]; } if(dp){ if(!disc_init(dp)){ fprintf(stderr,"cannot read disc image %s\n",dp); return 1; } } }
  hle_kernel_init();
  /* main task */
  Cpu c; memset(&c,0,sizeof c);
  u32 stk=STACK_TOP-STACK_SIZE;
  c.r[13]=STACK_TOP-16; c.r[10]=stk+0x800;
  c.r[5]=0; c.r[6]=0; c.r[7]=KB_ADDR;
  c.r[14]=0xFFFF0000u;
  if(getenv("SS_DUMPTHREADS")){ extern void sched_dump(void); extern DWORD WINAPI dump_thr(LPVOID); CreateThread(0,0,dump_thr,0,0,0); }
  if(getenv("SS_MEMSNAP")){ extern DWORD WINAPI memsnap_thr(LPVOID); CreateThread(0,0,memsnap_thr,0,0,0); }
  f_100(&c);
  fprintf(stderr,"main returned\n");
  return 0;
}

void sched_dump(void);
DWORD WINAPI dump_thr(LPVOID u){ (void)u; Sleep(atoi(getenv("SS_DUMPTHREADS"))*1000); sched_dump(); fflush(stderr); return 0; }

/* debug: SS_MEMSNAP="t1,t2,..." seconds -> SS_MEMSNAP_DIR/memNNN.bin (first 16MB of guest RAM) */
DWORD WINAPI memsnap_thr(LPVOID u){ (void)u; char buf[256]; strncpy(buf,getenv("SS_MEMSNAP"),255); buf[255]=0; DWORD t0=GetTickCount();
  for(char*t=strtok(buf,",");t;t=strtok(0,",")){ double sec=atof(t); while((GetTickCount()-t0)<sec*1000) Sleep(5);
    char fn[600]; snprintf(fn,sizeof fn,"%s/mem%03d.bin",getenv("SS_MEMSNAP_DIR"),(int)sec); FILE*f=fopen(fn,"wb"); if(f){ fwrite(g_mem,1,0x1000000,f); fclose(f); } }
  return 0; }
