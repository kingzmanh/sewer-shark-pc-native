/* Kernel objects: items, threads, signals, message ports, semaphores, IO requests, devices */
#include "sched.h"
extern ItemEnt* item_ent(int item);
extern void hle_register(const HleEnt*,int);
extern int g_trace;
#define H(n) static void h_##n(Cpu*c)
#define A(i) ARG(c,i)

/* guest struct offsets */
#define N_NEXT 0
#define N_PREV 4
#define N_SUB 8
#define N_TYPE 9
#define N_PRI 10
#define N_FLAGS 11
#define N_SIZE 12
#define N_NAME 16
#define N_ITEM 24
#define N_OWNER 28
#define MSG_REPLYPORT 36
#define MSG_RESULT 40
#define MSG_DATAPTR 44
#define MSG_DATASIZE 48
#define MSG_MSGPORT 52
#define MSG_DATAPTRSIZE 56
#define MP_SIGNAL 36
#define MP_MSGS 40
#define MP_USERDATA 72
#define IO_DEV 44
#define IO_INFO 52
#define IO_ACTUAL 84
#define IO_FLAGS 88
#define IO_ERROR 92
#define IO_MSGITEM 104

#define TAG_NAME 1
#define TAG_PRI 2
#define SEMA4_WAIT 1

enum { NT_FOLIO=4, NT_TASK=5, NT_SEMA=7, NT_MSG=9, NT_PORT=10, NT_IOREQ=14, NT_DEVICE=15, NT_TIMER=16 };

/* list helpers (same layout as hle_kernel.c) */
static void l_init(u32 l){ wr32(l+20,l+24); wr32(l+24,0); wr32(l+28,l+20); }
static void n_remove(u32 n){ u32 nx=rd32(n), pv=rd32(n+4); wr32(pv,nx); wr32(nx+4,pv); }
static int  l_empty(u32 l){ return rd32(rd32(l+20))==0; }
static void l_addtail_pri(u32 l,u32 n){ u8 pri=rd8(n+10); u32 p=rd32(l+20); while(rd32(p) && rd8(p+10)>=pri) p=rd32(p); u32 pv=rd32(p+4); wr32(n,p); wr32(n+4,pv); wr32(pv,n); wr32(p+4,n); }

/* ---- tag walking ---- */
typedef struct { u32 tag, arg; } Tag;
static int tag_next(u32* pp, Tag* t){
  for(;;){ u32 p=*pp; if(!p) return 0; t->tag=rd32(p); t->arg=rd32(p+4); *pp=p+8;
    if(t->tag==0) return 0; if(t->tag==254){ *pp=t->arg; continue; } if(t->tag==255) continue; return 1; }
}

/* ---- create nodes ---- */
static u32 node_alloc(int sub,int type,u32 size,const char*name,int* item_out,void* obj){
  u32 n=gm_alloc(size,0x100);
  wr8(n+N_SUB,sub); wr8(n+N_TYPE,type); wr32(n+N_SIZE,size);
  if(name){ u32 s=gm_alloc(strlen(name)+1,0); gput_str(s,name); wr32(n+N_NAME,s); }
  int it=item_new(type,n,name); ItemEnt*e=item_ent(it); e->obj=obj; wr32(n+N_ITEM,it);
  wr32(n+N_OWNER, g_cur?g_cur->item:0);
  *item_out=it; return n;
}

static int g_stackpool;
static int create_item(u32 ctype,u32 tags,u32 size){
  int sub=ctype>>8, type=ctype&0xff;
  const char* name=0; int pri=100; u32 t1=tags; Tag t;
  if(g_trace){ u32 tp=tags; Tag tt; fprintf(stderr,"[kobj] CreateItem ctype=%x tags:",ctype); while(tag_next(&tp,&tt)) fprintf(stderr," %u=%x",tt.tag,tt.arg); fputc(10,stderr); }
  /* first pass: common tags */
  while(tag_next(&t1,&t)){ if(t.tag==TAG_NAME) name=gstr(t.arg); else if(t.tag==TAG_PRI) pri=(int)t.arg; }
  char nm[48]; if(name){ strncpy(nm,name,47); nm[47]=0; name=nm; }
  int item=0; u32 n;
  if(sub!=1){
    n=node_alloc(sub,type,128,name,&item,g_cur); wr32(n+N_FLAGS,0);
    if(sub==4 && type==5){ u32 sig=0; for(int b=6;b<31;b++) if(!(g_cur->alloc&(1u<<b))){ sig=1u<<b; g_cur->alloc|=sig; break; } wr32(n+36,sig); }
    if(getenv("HLE_LENIENT")||g_trace) fprintf(stderr,"[kobj] CreateItem sub %d type %d name %s -> %x (generic)\n",sub,type,name?name:"-",item);
    return item; }
  if(0){ fprintf(stderr,"[kobj] CreateItem subsys %d type %d unsupported (tags %x name %s)\n",sub,type,tags,name?name:"-"); return -1; }
  switch(type){
  case NT_TASK: {
    u32 pc=0,sp=0,ssz=0x4000; u32 base=0; t1=tags;
    while(tag_next(&t1,&t)){ if(t.tag==10) pc=t.arg; else if(t.tag==12) ssz=t.arg; else if(t.tag==15) sp=t.arg; }
    if(!sp){ fprintf(stderr,"[kobj] CreateItem TASK without SP (not a thread) unsupported\n"); return -1; }
    (void)base;
    u32 tmp[1]; Thr* th=thr_create(name,pri,pc,sp,tmp,sp-ssz);
    n=node_alloc(1,NT_TASK,256,name,&item,th); th->item=item; th->task=n; wr32(n+N_OWNER,item);
    wr32(n+36,g_cur->task); wr32(n+168,rd32(g_cur->task+168)); wr32(n+60,sp-ssz); wr32(n+64,ssz);
    wr8(n+N_PRI,(u8)pri);
    return item; }
  case NT_SEMA: n=node_alloc(1,NT_SEMA,80,name,&item,0); l_init(n+48); wr32(n+40,0); return item;
  case NT_MSG: {
    n=node_alloc(1,NT_MSG,68,name,&item,0); t1=tags; u32 ds=0;
    while(tag_next(&t1,&t)){ if(t.tag==10) wr32(n+MSG_REPLYPORT,t.arg); else if(t.tag==11) wr8(n+N_FLAGS,rd8(n+N_FLAGS)|4); else if(t.tag==12){ ds=t.arg; wr8(n+N_FLAGS,rd8(n+N_FLAGS)|8); } }
    if(ds){ u32 b=gm_alloc(ds,0x100); wr32(n+MSG_DATAPTR,b); wr32(n+MSG_DATAPTRSIZE,ds); }
    wr8(n+N_PRI,(u8)pri);
    return item; }
  case NT_PORT: {
    n=node_alloc(1,NT_PORT,80,name,&item,g_cur); l_init(n+MP_MSGS); t1=tags; u32 sig=0;
    while(tag_next(&t1,&t)){ if(t.tag==10) sig=t.arg; else if(t.tag==11) wr32(n+MP_USERDATA,t.arg); }
    if(!sig){ for(int b=6;b<31;b++) if(!(g_cur->alloc&(1u<<b))){ sig=1u<<b; g_cur->alloc|=sig; break; } }
    wr32(n+MP_SIGNAL,sig); return item; }
  case NT_IOREQ: {
    n=node_alloc(1,NT_IOREQ,112,name,&item,g_cur); t1=tags; ItemEnt*e=item_ent(item);
    while(tag_next(&t1,&t)){ if(t.tag==10) wr32(n+100,t.arg); else if(t.tag==11){ e->aux=t.arg; wr32(n+IO_DEV,item_ptr(t.arg)); } }
    wr8(n+N_PRI,(u8)pri); wr32(n+IO_FLAGS,1);
    if(rd32(n+100)){ int mi; u32 m=node_alloc(1,NT_MSG,68,0,&mi,0); wr32(n+IO_MSGITEM,mi); (void)m; }
    return item; }
  default:
    fprintf(stderr,"[kobj] CreateItem kernel type %d unsupported\n",type); return -1;
  }
}
H(CreateSizedItem){ RET(c,create_item(A(0),A(1),A(2))); }

static ItemEnt* find_named(int sub,int type,const char*nm){
  for(int i=1;i<4096;i++){ ItemEnt*e=&g_items[i]; if(e->used && e->type==type && !strcasecmp(e->name,nm)) return e; }
  (void)sub; return 0;
}
static int find_item(u32 ctype,u32 tags,int open){
  Tag t; u32 p=tags; const char*nm=0;
  while(tag_next(&p,&t)){ if(t.tag==TAG_NAME) nm=gstr(t.arg); }
  if(!nm) return -1;
  ItemEnt*e=find_named(ctype>>8,ctype&0xff,nm);
  if(!e){ if(g_trace||getenv("HLE_MISS")) fprintf(stderr,"[kobj] FindItem(type %x, \"%s\") not found\n",ctype,nm); return -2; }
  if(open) e->open++;
  return 0x100+(int)(e-g_items)*3;
}
H(FindItem){ RET(c,find_item(A(0),A(1),0)); }
H(FindAndOpenItem){ RET(c,find_item(A(0),A(1),1)); }
H(OpenItem){ ItemEnt*e=item_ent(A(0)); if(!e){ RET(c,-1); return; } e->open++; RET(c,A(0)); }
H(CloseItem){ ItemEnt*e=item_ent(A(0)); if(e&&e->open) e->open--; RET(c,0); }
H(DeleteItem){
  int it=A(0); ItemEnt*e=item_ent(it); if(!e){ RET(c,-1); return; }
  if(e->type==NT_TASK){ Thr*t=(Thr*)e->obj; if(t==g_cur){ t->state=3; sched(); } else if(t) t->state=3; }
  if(e->type==NT_PORT||e->type==NT_MSG||e->type==NT_SEMA||e->type==NT_IOREQ||e->type==NT_TASK){ /* leak guest struct: harmless */ }
  e->used=0; RET(c,0); }
H(SetItemPri){ ItemEnt*e=item_ent(A(0)); if(!e){ RET(c,-1); return; } u32 p=e->ptr; int old=rd8(p+N_PRI); wr8(p+N_PRI,(u8)A(1)); if(e->type==NT_TASK&&e->obj) ((Thr*)e->obj)->pri=(int)A(1); RET(c,old); }
H(SetItemOwner){ RET(c,0); }
H(Yield){ thr_yield(); }
H(ControlMem){ RET(c,0); }

/* ---- signals ---- */
H(AllocSignal){ u32 m=A(0); Thr*t=g_cur;
  if(m==0){ for(int b=6;b<31;b++) if(!(t->alloc&(1u<<b))){ m=1u<<b; break; } if(!m){ RET(c,-1); return; } }
  if(t->alloc&m){ RET(c,-1); return; } t->alloc|=m; RET(c,m); }
H(FreeSignal){ g_cur->alloc&=~A(0); RET(c,0); }
H(WaitSignal){ RET(c,thr_wait(A(0))); }
H(SendSignal){ ItemEnt*e=item_ent(A(0)); if(!e||e->type!=NT_TASK){ RET(c,-1); return; } thr_signal((Thr*)e->obj,A(1)); RET(c,0); }
H(SetExitStatus){ RET(c,0); }
H(Print3DOHeader){ RET(c,0); }

/* ---- messages ---- */
static void port_check(u32 port,const char*op){
  if(!g_trace) return; u32 l=port+MP_MSGS, prev=l+20, n=rd32(l+20); int k=0;
  while(rd32(n)){ if(item_ptr(rd32(n+N_ITEM))!=n || rd32(n+4)!=prev || ++k>16){ fprintf(stderr,"[port] BAD list after %s: port %x node %x prev %x item %x",op,port,n,rd32(n+4),rd32(n+N_ITEM)); fputc(10,stderr); exit(9);} prev=n; n=rd32(n); }
  if(rd32(l+28)!=prev && k){ fprintf(stderr,"[port] BAD tail after %s port %x",op,port); fputc(10,stderr); exit(9);} }
static Thr* port_owner(u32 port){ ItemEnt*e=item_ent(rd32(port+N_ITEM)); return e?(Thr*)e->obj:0; }
int (*g_port_hook)(int portitem,int msgitem);
static void port_put(int portitem,int msgitem){
  if(g_port_hook && g_port_hook(portitem,msgitem)) return;
  u32 port=item_ptr(portitem), msg=item_ptr(msgitem);
  wr32(msg+MSG_MSGPORT,portitem);
  l_addtail_pri(port+MP_MSGS,msg); port_check(port,"put");
  Thr*o=port_owner(port); if(g_trace) fprintf(stderr,"[port] put msg %x -> port %x (owner %s sig %x)\n",msgitem,portitem,o?o->name:"?",rd32(port+MP_SIGNAL)); if(o) thr_signal(o,rd32(port+MP_SIGNAL));
}
H(SendMsg){ /* (port,msg,dataptr,datasize) */
  u32 port=item_ptr(A(0)), msg=item_ptr(A(1)); if(!port||!msg){ RET(c,-1); return; }
  if((rd8(msg+N_FLAGS)&8) && rd32(msg+MSG_DATAPTRSIZE)){ u32 b=rd32(msg+MSG_DATAPTR); u32 n=A(3); if(n>rd32(msg+MSG_DATAPTRSIZE)) n=rd32(msg+MSG_DATAPTRSIZE); memmove(g_mem+b,g_mem+(A(2)&(MEM_SIZE-1)),n); wr32(msg+MSG_DATASIZE,n); }
  else { wr32(msg+MSG_DATAPTR,A(2)); wr32(msg+MSG_DATASIZE,A(3)); }
  wr8(msg+N_FLAGS,(rd8(msg+N_FLAGS)|1)&~2);
  port_put(A(0),A(1)); RET(c,0); }
H(ReplyMsg){ /* (msg,result,dataptr,datasize) */
  int mi=A(0); u32 msg=item_ptr(mi); if(!msg){ RET(c,-1); return; }
  wr32(msg+MSG_RESULT,A(1)); if(!(rd8(msg+N_FLAGS)&8)){ wr32(msg+MSG_DATAPTR,A(2)); wr32(msg+MSG_DATASIZE,A(3)); }
  wr8(msg+N_FLAGS,(rd8(msg+N_FLAGS)|2)&~1);
  int rp=rd32(msg+MSG_REPLYPORT); if(!rp){ RET(c,0); return; } port_put(rp,mi); RET(c,0); }
static int port_get(u32 port){ if(l_empty(port+MP_MSGS)) return 0; u32 m=rd32(port+MP_MSGS-20+20); m=rd32(port+MP_MSGS+20); if(g_trace){ int it=rd32(m+N_ITEM); if(item_ptr(it)!=m){ fprintf(stderr,"[port] CORRUPT list: node %x item %x port %x (first=%x next=%x prev=%x)",m,it,port,rd32(port+MP_MSGS+20),rd32(m),rd32(m+4)); fputc(10,stderr); for(int k=0;k<8;k++) fprintf(stderr," %08x",rd32(port+MP_MSGS+4*k)); fputc(10,stderr); exit(9);} }
  n_remove(m); wr32(m+MSG_MSGPORT,0); return rd32(m+N_ITEM); }
H(GetMsg){ u32 port=item_ptr(A(0)); RET(c,port?port_get(port):0); }
H(GetThisMsg){ RET(c,A(0)); }
H(WaitPort){ int pi=A(0); u32 port=item_ptr(pi); if(!port){ RET(c,-1); return; }
  for(;;){ int m=port_get(port); if(m){ if(g_trace){ u32 mp=item_ptr(m); fprintf(stderr,"[port] %s got msg %x (flags %x d=%x/%x)\n",g_cur->name,m,rd8(mp+N_FLAGS),rd32(mp+MSG_DATAPTR),rd32(mp+MSG_DATASIZE)); } RET(c,m); return; } if(g_trace) fprintf(stderr,"[port] %s waits port %x sig %x\n",g_cur->name,pi,rd32(port+MP_SIGNAL)); thr_wait(rd32(port+MP_SIGNAL)); } }

/* ---- semaphores ---- */
H(LockSemaphore){ u32 s=item_ptr(A(0)); if(!s){ RET(c,-1); return; }
  for(;;){ u32 owner=rd32(s+40); if(!owner||owner==(u32)g_cur->item){ wr32(s+40,g_cur->item); wr32(s+44,rd32(s+44)+1); RET(c,1); return; }
    if(!(A(1)&SEMA4_WAIT)){ RET(c,0); return; } thr_yield(); if(rd32(s+40)){ g_cur->state=2; g_cur->waitbits=0x40000000; /* poll */ g_cur->state=0; thr_yield(); } } }
H(UnlockSemaphore){ u32 s=item_ptr(A(0)); if(!s){ RET(c,-1); return; } int n=rd32(s+44)-1; wr32(s+44,n<0?0:n); if(n<=0) wr32(s+40,0); RET(c,0); }

/* ---- devices & IO ---- */
extern int dev_send(Cpu*c,int ior,int devtype);     /* implemented in hle_dev.c: returns 1 if completed synchronously */
void io_complete(int ior,int err,int actual){
  u32 p=item_ptr(ior); if(!p) return;
  wr32(p+IO_ERROR,err); wr32(p+IO_ACTUAL,actual); wr32(p+IO_FLAGS,rd32(p+IO_FLAGS)|1);
  int rp=rd32(p+100); if(rp){ int mi=rd32(p+IO_MSGITEM); u32 m=item_ptr(mi); wr32(m+MSG_DATAPTR,ior); wr32(m+MSG_DATASIZE,0); wr32(m+MSG_REPLYPORT,0); port_put(rp,mi); } else { ItemEnt*e=item_ent(ior); if(e&&e->obj) thr_signal((Thr*)e->obj,8); }
  thr_wake_io(ior);
}
static void io_start(Cpu*c,int ior,u32 info){
  u32 p=item_ptr(ior);
  if(info) memmove(g_mem+p+IO_INFO,g_mem+info,32);
  wr32(p+IO_FLAGS,rd32(p+IO_FLAGS)&~1u); wr32(p+IO_ERROR,0);
  ItemEnt*e=item_ent(ior);
  dev_send(c,ior,e?(int)e->aux:0);
}
H(SendIO){ int ior=A(0); if(!item_ptr(ior)){ RET(c,-1); return; } io_start(c,ior,A(1)); RET(c,0); }
static void io_wait(int ior){ u32 p=item_ptr(ior); while(!(rd32(p+IO_FLAGS)&1)){ g_cur->waitio=ior; g_cur->state=2; g_cur->waitbits=0; sched(); } }
H(WaitIO){ int ior=A(0); if(!item_ptr(ior)){ RET(c,-1); return; } io_wait(ior); RET(c,(s32)rd32(item_ptr(ior)+IO_ERROR)); }
H(DoIO){ int ior=A(0); if(!item_ptr(ior)){ RET(c,-1); return; } io_start(c,ior,A(1)); io_wait(ior); RET(c,(s32)rd32(item_ptr(ior)+IO_ERROR)); }
H(AbortIO){ RET(c,0); }
H(CheckIO){ u32 p=item_ptr(A(0)); RET(c,p?(rd32(p+IO_FLAGS)&1):-1); }
H(CompleteIO){ RET(c,0); }

/* ---- time ---- */
H(SampleSystemTime){ u64 t=now_us(); RET(c,(u32)(t/1000000)); c->r[1]=(u32)(t%1000000); }
H(ReadHardwareRandomNumber){ RET(c,(u32)rand()*2654435761u); }
H(DiscOsVersion){ RET(c,0x00010000); }
H(ItemOpened){ RET(c,0); }

static const HleEnt tab[]={
 {"CreateSizedItem",h_CreateSizedItem},{"FindItem",h_FindItem},{"FindAndOpenItem",h_FindAndOpenItem},{"OpenItem",h_OpenItem},{"CloseItem",h_CloseItem},
 {"DeleteItem",h_DeleteItem},{"SetItemPri",h_SetItemPri},{"SetItemOwner",h_SetItemOwner},{"Yield",h_Yield},{"ControlMem",h_ControlMem},
 {"AllocSignal",h_AllocSignal},{"FreeSignal",h_FreeSignal},{"WaitSignal",h_WaitSignal},{"SendSignal",h_SendSignal},{"SetExitStatus",h_SetExitStatus},{"Print3DOHeader",h_Print3DOHeader},
 {"SendMsg",h_SendMsg},{"SendSmallMsg",h_SendMsg},{"PutMsg",h_SendMsg},{"ReplyMsg",h_ReplyMsg},{"ReplySmallMsg",h_ReplyMsg},{"GetMsg",h_GetMsg},{"GetThisMsg",h_GetThisMsg},{"WaitPort",h_WaitPort},{"oldWaitPort",h_WaitPort},
 {"LockSemaphore",h_LockSemaphore},{"LockItem",h_LockSemaphore},{"UnlockSemaphore",h_UnlockSemaphore},{"UnlockItem",h_UnlockSemaphore},
 {"SendIO",h_SendIO},{"WaitIO",h_WaitIO},{"DoIO",h_DoIO},{"AbortIO",h_AbortIO},{"externalCheckIO",h_CheckIO},{"CompleteIO",h_CompleteIO},
 {"SampleSystemTime",h_SampleSystemTime},{"ReadHardwareRandomNumber",h_ReadHardwareRandomNumber},{"DiscOsVersion",h_DiscOsVersion},{"ItemOpened",h_ItemOpened},
};
void hle_kobj_init(void){
  hle_register(tab,sizeof tab/sizeof tab[0]);
}

/* exported helper for other folios */
int kobj_new_node(int sub,int type,u32 size,const char*name){ int it=0; node_alloc(sub,type,size,name,&it,g_cur); return it; }

int kobj_new_port(const char*name){ int it=0; u32 n=node_alloc(1,NT_PORT,80,name,&it,0); l_init(n+MP_MSGS); wr32(n+MP_SIGNAL,0); return it; }
void kobj_port_put(int port,int msg){ port_put(port,msg); }
void kobj_reply_msg(int mi,u32 result){ u32 msg=item_ptr(mi); if(!msg) return; wr32(msg+MSG_RESULT,result); wr8(msg+N_FLAGS,(rd8(msg+N_FLAGS)|2)&~1); int rp=rd32(msg+MSG_REPLYPORT); if(rp) port_put(rp,mi); }
