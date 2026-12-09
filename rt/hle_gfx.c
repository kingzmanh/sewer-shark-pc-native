/* Graphics folio replacement: screen groups, bitmaps, cel engine (software), display */
#include "sched.h"
extern ItemEnt* item_ent(int item);
extern void hle_register(const HleEnt*,int);
extern int g_trace;
extern void video_present(u32 fb, int w, int h);
#define H(n) static void h_##n(Cpu*c)
#define A(i) ARG(c,i)

/* ---- guest struct offsets (3do/graphics.h) ---- */
#define SG_Y 36
#define SG_SCREENHEIGHT 40
#define SG_DISPLAYHEIGHT 44
#define SG_SCREENLIST 88            /* List at +88 (after sg_SharedList @48, Add_SG_Called @80) */
#define SC_SGPTR 36
#define SC_BITMAPCOUNT 52
#define SC_BITMAPLIST 56
#define SC_TEMPBITMAP 120
#define BM_BUFFER 36
#define BM_WIDTH 40
#define BM_HEIGHT 44
#define BM_FLAGS 52
#define BM_CLIPW 56
#define BM_CLIPH 60
#define BM_CLIPX 64
#define BM_CLIPY 68
#define BM_SIZE 132
#define SC_SIZE 124
#define SG_SIZE 120

typedef struct { u32 tag, arg; } Tag;
static int tag_next(u32* pp, Tag* t){
  for(;;){ u32 p=*pp; if(!p) return 0; t->tag=rd32(p); t->arg=rd32(p+4); *pp=p+8;
    if(t->tag==0) return 0; if(t->tag==254){ *pp=t->arg; continue; } if(t->tag==255) continue; return 1; }
}
static void l_init(u32 l){ wr32(l+20,l+24); wr32(l+24,0); wr32(l+28,l+20); }
static void l_addtail(u32 l,u32 n){ u32 last=rd32(l+28); wr32(n,l+24); wr32(n+4,last); wr32(last,n); wr32(l+28,n); }

static u32 g_front_fb; static int g_front_w=320, g_front_h=240;
static void xh_snapshot(int k);
static u8 g_snap[3][640*480*2]; static volatile int g_snap_cur=-1, g_snap_w, g_snap_h;
static int g_vbl_count;

static int new_node(int type,u32 size,u32*pp){ u32 n=gm_alloc(size,0x100); wr8(n+8,3); wr8(n+9,type); wr32(n+12,size); int it=item_new(30+type,n,""); wr32(n+24,it); wr32(n+28,g_cur?g_cur->item:0); *pp=n; return it; }

/* CreateScreenGroup(Item* screenItems, TagArg* tags) */
H(CreateScreenGroup){
  u32 arr=A(0), tags=A(1); Tag t;
  int nscreens=1, dispH=240, scrH=0, nbm=1; u32 wArr=0,hArr=0,bufArr=0;
  u32 tp=tags;
  while(tag_next(&tp,&t)){
    switch(t.tag){ case 1: dispH=t.arg; break; case 2: nscreens=t.arg; break; case 3: scrH=t.arg; break; case 4: nbm=t.arg; break;
      case 5: wArr=t.arg; break; case 6: hArr=t.arg; break; case 7: bufArr=t.arg; break; default: break; }
  }
  if(!scrH) scrH=dispH;
  if(g_trace) fprintf(stderr,"[gfx] CreateScreenGroup screens=%d dispH=%d scrH=%d bitmaps=%d wArr=%x hArr=%x bufArr=%x\n",nscreens,dispH,scrH,nbm,wArr,hArr,bufArr);
  u32 sg; int sgi=new_node(1,SG_SIZE,&sg);
  wr32(sg+SG_Y,0); wr32(sg+SG_SCREENHEIGHT,scrH); wr32(sg+SG_DISPLAYHEIGHT,dispH); l_init(sg+48); l_init(sg+SG_SCREENLIST);
  int bidx=0;
  for(int s=0;s<nscreens;s++){
    u32 sc; int si=new_node(2,SC_SIZE,&sc);
    wr32(sc+SC_SGPTR,sg); wr32(sc+SC_BITMAPCOUNT,nbm); l_init(sc+SC_BITMAPLIST); l_init(sc+88);
    for(int b=0;b<nbm;b++,bidx++){
      u32 bm; int bi=new_node(3,BM_SIZE,&bm); (void)bi;
      int w=wArr?(int)rd32(wArr+4*(b)):320, h=hArr?(int)rd32(hArr+4*(b)):scrH;
      u32 buf=bufArr?rd32(bufArr+4*bidx):0;
      if(!buf) buf=gm_alloc(((u32)w*h*2+2047)&~2047u,0x100|0x02000000);
      wr32(bm+BM_BUFFER,buf); wr32(bm+BM_WIDTH,w); wr32(bm+BM_HEIGHT,h); wr32(bm+BM_CLIPW,w); wr32(bm+BM_CLIPH,h);
      l_addtail(sc+SC_BITMAPLIST,bm);
      if(b==0) wr32(sc+SC_TEMPBITMAP,bm);
      if(g_trace) fprintf(stderr,"[gfx]   screen %d item %x bitmap item %x buf=%x %dx%d\n",s,si,rd32(bm+24),buf,w,h);
    }
    l_addtail(sg+SG_SCREENLIST,sc);
    if(arr) wr32(arr+4*s,si);
  }
  RET(c,sgi);
}
static u32 first_bitmap_of_screen(int screenItem){ u32 sc=item_ptr(screenItem); if(!sc) return 0; return rd32(sc+SC_TEMPBITMAP); }
H(AddScreenGroup){ RET(c,0); }
H(RemoveScreenGroup){ RET(c,0); }
H(DeleteScreenGroup){ RET(c,0); }
H(DisplayScreen){
  u32 bm=first_bitmap_of_screen(A(0));
  if(getenv("FRONT_LOG")){ int n=0; u32 b0=bm?rd32(bm+BM_BUFFER):0; for(int y=140;y<230;y++) for(int x=240;x<300;x++){ u32 a=b0+((y>>1)*320*4)+((y&1)<<1)+(x<<2); if(rd8(a)||rd8(a+1)) n++; } fprintf(stderr,"[display] screen %x -> buf %x cardpix=%d\n",A(0),b0,n); }
  if(bm){ g_front_fb=rd32(bm+BM_BUFFER); g_front_w=rd32(bm+BM_WIDTH); g_front_h=rd32(bm+BM_HEIGHT);
    /* snapshot at flip time: the game starts clearing the old front buffer right away, the presenter must never read live memory */
    u32 n=(u32)g_front_w*g_front_h*2; if(n<=sizeof g_snap[0]){ int nx=(g_snap_cur+1)%3; memcpy(g_snap[nx],g_mem+(g_front_fb&(MEM_SIZE-1)),n); g_snap_w=g_front_w; g_snap_h=g_front_h;
      xh_snapshot(nx); g_snap_cur=nx; } }
  RET(c,0); }
H(GetVBLAttrs){ RET(c,0); }
H(SetVBLAttrs){ RET(c,0); }
H(Nop0){ RET(c,0); }
H(SetClipWidth){ u32 b=item_ptr(A(0)); if(b) wr32(b+BM_CLIPW,A(1)); RET(c,0); }
H(SetClipHeight){ u32 b=item_ptr(A(0)); if(b) wr32(b+BM_CLIPH,A(1)); RET(c,0); }
H(SetClipOrigin){ u32 b=item_ptr(A(0)); if(b){ wr32(b+BM_CLIPX,A(1)); wr32(b+BM_CLIPY,A(2)); } RET(c,0); }
H(MapCel){
  u32 ccb=A(0), q=A(1);
  s32 x0=rd32(q),y0=rd32(q+4),x1=rd32(q+8),y1=rd32(q+12),x2=rd32(q+16),y2=rd32(q+20),x3=rd32(q+24),y3=rd32(q+28);
  s32 w=rd32(ccb+0x3c), h=rd32(ccb+0x40);
  if(!w||!h){ RET(c,0); return; }
  wr32(ccb+16,((u32)x0<<16)+0x8000); wr32(ccb+20,((u32)y0<<16)+0x8000);
  wr32(ccb+24,((x1-x0)<<20)/w); wr32(ccb+28,((y1-y0)<<20)/w);
  wr32(ccb+32,((x3-x0)<<16)/h); wr32(ccb+36,((y3-y0)<<16)/h);
  wr32(ccb+40,((x2-x3-x1+x0)<<20)/(w*h)); wr32(ccb+44,((y2-y3-y1+y0)<<20)/(w*h));
  RET(c,0);
}

/* =========================  cel engine  ========================= */
typedef struct { u32 buf; int w,h; int clipw,cliph; } Dst;
static u16 g_plut[32];
static inline u32 fb_off(int x,int y,int w){ return (u32)(((y>>1)*w*4)+((y&1)<<1)+(x<<2)); }
static inline int  cel_put(const Dst*d,int x,int y,u16 p){
  if(x<0||y<0||x>=d->clipw||y>=d->cliph) return 0;
  u32 a=d->buf+fb_off(x,y,d->w); g_mem[(a)&(MEM_SIZE-1)]=(u8)(p>>8); g_mem[(a+1)&(MEM_SIZE-1)]=(u8)p; return 1; }
static const int BPPT[8]={1,1,2,4,6,8,16,1};

typedef struct { const u8* b; u32 bitpos; } BR;
static u32 br_read(BR*r,int n){ u32 v=0; for(int i=0;i<n;i++){ u32 by=r->b[r->bitpos>>3]; v=(v<<1)|((by>>(7-(r->bitpos&7)))&1); r->bitpos++; } return v; }

typedef struct { u32 flags,pre0,pre1,pixc; int bpp; u32 plutbits,pixmask; int lrform; } CelCtx;

static int pdec(const CelCtx*cx,u32 pix,u16*out){
  u32 pre0=cx->pre0; u16 pres;
  switch(pre0&7){
  case 0: case 1: case 2: case 3: pres=g_plut[(cx->plutbits+((pix&cx->pixmask)*2))>>1]; break;
  case 4: pres=(u16)((g_plut[(pix>>1)&31]&0x7fff)+(((pix>>6)&1)<<15)); pres=(u16)((g_plut[pix&31]&0x7fff)|((pix&0x20)<<10)); break;
  case 5: if(pre0&0x10) pres=(u16)(((pix&0xe0)<<7)|((pix&0x1c)<<5)|((pix&3)<<3)); else pres=g_plut[pix&31]; break;
  default: if(pre0&0x10) pres=(u16)pix; else { pres=g_plut[pix&31]; pres=(u16)((pres&0x7fff)|(pix&0x8000)); } break; }
  *out=pres;
  return (!(cx->flags&0x20) && (pres&0x7fff)==0);   /* transparent */
}

static u16 pproc(const CelCtx*cx,const Dst*d,int x,int y,u16 pix){
  (void)cx;(void)d;(void)x;(void)y; return pix;
}

static void draw_cel_pixel_box(const CelCtx*cx,const Dst*d,u16 pix,int x0,int y0,int x1,int y1){
  /* fill box [x0,x1) x [y0,y1) (handles flips) */
  int ax=x0<x1?x0:x1, bx=x0<x1?x1:x0, ay=y0<y1?y0:y1, by=y0<y1?y1:y0;
  if(ax==bx) bx=ax+1; if(ay==by) by=ay+1;
  for(int y=ay;y<by;y++) for(int x=ax;x<bx;x++) cel_put(d,x,y,pproc(cx,d,x,y,pix));
}

static int g_cel_log=0;
static void draw_cel(const Dst*d,u32*pcur,u32*pnext){
  u32 cur=*pcur;
  u32 flags=rd32(cur); u32 next=rd32(cur+4); u32 src=rd32(cur+8); u32 plut=rd32(cur+12);
  u32 p=cur+16;
  static s32 sxp,syp; s32 xpos=rd32(p), ypos=rd32(p+4); p+=8;
  if(!(flags&0x00200000)){ xpos=sxp; ypos=syp; }
  s32 hdx=0,hdy=0,vdx=0,vdy=0,hddx=0,hddy=0; u32 pixc=0,pre0,pre1=0;
  if(flags&0x04000000){ hdx=(s32)rd32(p)>>4; hdy=(s32)rd32(p+4)>>4; vdx=rd32(p+8); vdy=rd32(p+12); p+=16; }
  if(flags&0x02000000){ hddx=(s32)rd32(p)>>4; hddy=(s32)rd32(p+4)>>4; p+=8; }
  if(flags&0x01000000){ pixc=rd32(p); p+=4; }
  if(!(flags&0x20000000)) next+=cur+8; /* relative */
  if(!(flags&0x10000000)) src+=cur+12;
  if(!(flags&0x08000000)) plut+=cur+16;
  if(flags&0x00400000){ pre0=rd32(p); p+=4; if(!(flags&0x200)){ pre1=rd32(p); p+=4; } }
  else { pre0=rd32(src); src+=4; if(!(flags&0x200)){ pre1=rd32(src); src+=4; } }
  *pnext=(flags&0x40000000)?0:next;
  if(flags&0x80000000) return;                                    /* SKIP */
  CelCtx cx; cx.flags=flags; cx.pre0=pre0; cx.pre1=pre1; cx.pixc=pixc; cx.bpp=BPPT[pre0&7]; cx.lrform=(pre1&0x800)!=0;
  switch(pre0&7){ case 0: case 1: cx.plutbits=(flags&0x0f)*4; cx.pixmask=1; break; case 2: cx.plutbits=(flags&0x0e)*4; cx.pixmask=3; break; default: cx.plutbits=(flags&0x08)*4; cx.pixmask=15; break; }
  if(flags&0x00800000){ int n=((pre0&7)<=1)?2:((pre0&7)==2)?4:((pre0&7)==3)?16:32; for(int i=0;i<n;i++) g_plut[i]=(u16)((g_mem[(plut+2*i)&(MEM_SIZE-1)]<<8)|g_mem[(plut+2*i+1)&(MEM_SIZE-1)]); }
  int h=((pre0>>6)&0x3ff)+1; int skipx=(pre0>>24)&0xf; int bpp=cx.bpp;
  int w=(pre1&0x7ff)+1;
  sxp=xpos+(s32)((s64)h*vdx); syp=ypos+(s32)((s64)h*vdy);
  if(g_cel_log) fprintf(stderr,"[cel] ccb=%x src=%x plut=%x flags=%08x pre0=%08x pre1=%08x pixc=%08x %s %dx%d bpp=%d xy=%d.%d,%d.%d hd=%d,%d vd=%d,%d dd=%d,%d\n",cur,src,plut,flags,pre0,pre1,pixc,(flags&0x200)?"PACKED":"UNPACKED",w,h,bpp,xpos>>16,(xpos&0xffff)*100/65536,ypos>>16,(ypos&0xffff)*100/65536,hdx,hdy,vdx,vdy,hddx,hddy);
  const u8* mem=g_mem;
  s32 xvert=xpos,yvert=ypos; s32 ox=xpos,oy=ypos,ovx=vdx,ovy=vdy; int oh=h;
  /* orientation culling (ACW / ACCW) */
  {
    s64 cross=(s64)hdx*vdy-(s64)hdy*vdx;           /* positive: one winding */
    int acw=(flags&0x40000)!=0, accw=(flags&0x20000)!=0;
    if(hddx==0&&hddy==0){ if(cross>0 && !accw && !acw) { } }
    if(cross!=0){ int ccw=cross<0; if((ccw&&!accw)||(!ccw&&!acw)) { if(!(acw&&accw)){ if(g_cel_log) fprintf(stderr,"[cel] culled (cross=%lld acw=%d accw=%d)\n",(long long)cross,acw,accw); return; } } }
  }
  if(flags&0x200){
    /* packed */
    u32 pdata=src; int offl=(bpp<8)?1:2;
    for(int row=0;row<h;row++){
      BR br={mem+(pdata&(MEM_SIZE-1)),0};
      u32 off=br_read(&br,offl*8); u32 last=pdata+((off+2)<<2);
      s32 xcur=xvert,ycur=yvert; xvert+=vdx; yvert+=vdy;
      s32 chdx=hdx,chdy=hdy; hdx+=hddx; hdy+=hddy;
      int col=0; int skip=skipx;
      for(;;){
        if((br.bitpos>>3)+pdata>=last) break;
        u32 type=br_read(&br,2); u32 cnt=br_read(&br,6)+1;
        if(type==0) break;
        u16 rp=0; int rtr=1;
        if(type==3){ u32 v=br_read(&br,bpp); u16 o; rtr=pdec(&cx,v,&o); rp=o; }
        for(u32 i=0;i<cnt;i++){
          u16 pix=0; int tr=1;
          if(type==1){ u32 v=br_read(&br,bpp); u16 o; tr=pdec(&cx,v,&o); pix=o; }
          else if(type==3){ pix=rp; tr=rtr; }
          if(skip){ skip--; continue; }
          if(type!=2 && !tr) draw_cel_pixel_box(&cx,d,pix,xcur>>16,ycur>>16,(xcur+chdx+vdx)>>16,(ycur+chdy+vdy)>>16);
          xcur+=chdx; ycur+=chdy; col++;
        }
      }
      pdata=last;
    }
  } else {
    int offl=(bpp<8)?1:2; u32 off=(offl==1)?((pre1>>24)&0xff):((pre1>>16)&0x3ff); u32 rowb=(off+2)<<2;
    int hh=h; if(cx.lrform) hh<<=1;
    for(int row=0;row<hh;row++){
      u32 rs=cx.lrform? 0 : src+rowb*row;
      BR br={mem+(rs&(MEM_SIZE-1)),0};
      s32 xcur=xvert,ycur=yvert; xvert+=vdx; yvert+=vdy;
      s32 chdx=hdx,chdy=hdy; hdx+=hddx; hdy+=hddy;
      br.bitpos=(u32)(bpp*skipx);
      for(int col=0;col<w-skipx;col++){
        u32 v=br_read(&br,bpp); u16 o; int tr=pdec(&cx,v,&o);
        if(!tr) draw_cel_pixel_box(&cx,d,o,xcur>>16,ycur>>16,(xcur+chdx+vdx)>>16,(ycur+chdy+vdy)>>16);
        xcur+=chdx; ycur+=chdy;
      }
    }
  }
}

static void cel_end(void){}
/* ---- smooth crosshair ----
   The game positions its 64x64 crosshair cel (CCB pointer in the variable at *0x217c98) at (X-32,Y-32) once per game
   frame (~15 fps). We render that cel into a private 64x64 sprite instead of the frame, and the presenter draws it at the
   mouse position every refresh. Visibility follows the game (SKIP flag / not drawn = hidden). */
#define XH_W 64
static u32 g_xh_buf;                       /* guest 64x64 interleaved buffer */
static int g_xh_seen, g_xh_x, g_xh_y; static u16 g_xh_spr[XH_W*XH_W];
static int g_xs_vis[3], g_xs_x[3], g_xs_y[3]; static u16 g_xs_spr[3][XH_W*XH_W];
static int g_xh_off=0;
static u32 xh_ccb(void){ if(g_xh_off) return 0; u32 v=rd32(0x217c98); if(!v) return 0; return rd32(v); }
static void xh_capture(u32* pccb,u32* pnext){
  u32 cur=*pccb;
  if(!g_xh_buf) g_xh_buf=gm_alloc(XH_W*XH_W*2,0x100);
  memset(g_mem+g_xh_buf,0,XH_W*XH_W*2);
  s32 sx=(s32)rd32(cur+16), sy=(s32)rd32(cur+20);
  wr32(cur+16,0); wr32(cur+20,0);
  Dst o; o.buf=g_xh_buf; o.w=XH_W; o.h=XH_W; o.clipw=XH_W; o.cliph=XH_W;
  u32 c2=cur; draw_cel(&o,&c2,pnext);
  wr32(cur+16,(u32)sx); wr32(cur+20,(u32)sy);
  if(rd32(cur)&0x80000000u) return;                       /* skipped = hidden */
  for(int y=0;y<XH_W;y++) for(int x=0;x<XH_W;x++){ u32 a=g_xh_buf+((y>>1)*XH_W*4)+((y&1)<<1)+(x<<2); g_xh_spr[y*XH_W+x]=(u16)((g_mem[a]<<8)|g_mem[a+1]); }
  g_xh_seen=1; g_xh_x=(sx>>16)+32; g_xh_y=(sy>>16)+32;
}
static void xh_snapshot(int k){ g_xs_vis[k]=g_xh_seen; if(g_xh_seen){ memcpy(g_xs_spr[k],g_xh_spr,sizeof g_xh_spr); g_xs_x[k]=g_xh_x; g_xs_y[k]=g_xh_y; } g_xh_seen=0; }
/* presenter side: crosshair of the presented snapshot (0 = hidden) */
int gfx_xhair(const u16** spr,int* x,int* y){ int k=g_snap_cur; if(k<0||!g_xs_vis[k]) return 0; *spr=g_xs_spr[k]; *x=g_xs_x[k]; *y=g_xs_y[k]; return XH_W; }
static int draw_cels_list(u32 bmItem,u32 ccb){
  u32 bm=item_ptr(bmItem); if(!bm||!ccb) return -1;
  Dst d; d.buf=rd32(bm+BM_BUFFER); d.w=rd32(bm+BM_WIDTH); d.h=rd32(bm+BM_HEIGHT); d.clipw=rd32(bm+BM_CLIPW); d.cliph=rd32(bm+BM_CLIPH);
  if(d.clipw<=0) d.clipw=d.w; if(d.cliph<=0) d.cliph=d.h;
  if(getenv("FRONT_LOG") && d.buf==g_front_fb) fprintf(stderr,"[front-draw] DrawCels into DISPLAYED buffer %x ccb=%x\n",d.buf,ccb);
  int guard=0;
  u32 xh=xh_ccb();
  while(ccb && guard++<100000){ u32 nx;
    if(xh && ccb==xh){ xh_capture(&ccb,&nx); ccb=nx; continue; }   /* crosshair: drawn by the presenter at mouse rate */
    draw_cel(&d,&ccb,&nx); ccb=nx; }
  return 0;
}
H(DrawCels){ RET(c,draw_cels_list(A(0),A(1))); }
H(DrawScreenCels){ u32 bm=first_bitmap_of_screen(A(0)); RET(c,bm? draw_cels_list(rd32(bm+24),A(1)) : -1); }

H(FillRect){ /* FillRect(bitmapItem, GrafCon*, Rect*) : Rect {int x1,y1,x2,y2}? 4 coords */
  u32 bm=item_ptr(A(0)); u32 gc=A(1), r=A(2); if(!bm){ RET(c,-1); return; }
  Dst d; d.buf=rd32(bm+BM_BUFFER); d.w=rd32(bm+BM_WIDTH); d.h=rd32(bm+BM_HEIGHT); d.clipw=d.w; d.cliph=d.h;
  int x0=rd32(r),y0=rd32(r+4),x1=rd32(r+8),y1=rd32(r+12); u16 col=(u16)rd32(gc+20);
  for(int y=y0;y<=y1;y++) for(int x=x0;x<=x1;x++) cel_put(&d,x,y,col);
  RET(c,0); }
H(SetScreenColors){ RET(c,0); }
H(GetFirstDisplayInfo){ RET(c,0); }

static const HleEnt tab[]={
 {"CreateScreenGroup",h_CreateScreenGroup},{"kAddScreenGroup",h_AddScreenGroup},{"kRemoveScreenGroup",h_RemoveScreenGroup},{"DeleteScreenGroup",h_DeleteScreenGroup},
 {"kDisplayScreen",h_DisplayScreen},{"GetVBLAttrs",h_GetVBLAttrs},{"kGetVBLAttrs",h_GetVBLAttrs},{"kSetVBLAttrs",h_SetVBLAttrs},{"SetVBLAttrs",h_SetVBLAttrs},
 {"kSetClipWidth",h_SetClipWidth},{"kSetClipHeight",h_SetClipHeight},{"kSetClipOrigin",h_SetClipOrigin},{"MapCel",h_MapCel},
 {"kDrawCels",h_DrawCels},{"DrawCels",h_DrawCels},{"kDrawScreenCels",h_DrawScreenCels},{"DrawScreenCels",h_DrawScreenCels},{"kFillRect",h_FillRect},
 {"kSetCEControl",h_Nop0},{"kSetCEWatchDog",h_Nop0},{"kSetReadAddress",h_Nop0},{"kResetReadAddress",h_Nop0},{"kSetScreenColors",h_SetScreenColors},{"kSetScreenColor",h_SetScreenColors},
 {"kResetScreenColors",h_Nop0},{"kSetVDL",h_Nop0},{"kSubmitVDL",h_Nop0},{"kModifyVDL",h_Nop0},{"kGetFirstDisplayInfo",h_GetFirstDisplayInfo},
 {"kEnableHAVG",h_Nop0},{"kDisableHAVG",h_Nop0},{"kEnableVAVG",h_Nop0},{"kDisableVAVG",h_Nop0},{"SetFGPen",h_Nop0},{"SetBGPen",h_Nop0},{"MoveTo",h_Nop0},
};
extern u32 folio_base(int);
static u32 g_gf;
static void vbl_tick(void*a){ (void)a; g_vbl_count++; wr32(g_gf+0x74,(u32)g_vbl_count); ev_add(16667,vbl_tick,0); }
void hle_gfx_init(void){ hle_register(tab,sizeof tab/sizeof tab[0]);
  g_gf=folio_base(F_GRAPHICS);
  wr32(g_gf+0x70,0); wr32(g_gf+0x78,0x3000100); wr32(g_gf+0x7c,0x3000200); wr32(g_gf+0x80,2048); wr32(g_gf+0x84,320); wr32(g_gf+0x88,240);
  wr32(g_gf+0xc4,16667); wr32(g_gf+0xc8,60); ev_add(16667,vbl_tick,0); if(getenv("CEL_LOG")) g_cel_log=1; }
int gfx_snap_index(void){ return g_snap_cur; }
const u8* gfx_snapshot(int*w,int*h){ int k=g_snap_cur; if(k<0) return 0; *w=g_snap_w; *h=g_snap_h; return g_snap[k]; }
u32 gfx_front(int*w,int*h){ *w=g_front_w; *h=g_front_h; return g_front_fb; }
