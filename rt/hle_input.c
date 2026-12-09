/* EventBroker replacement: keyboard / scripted pad -> ControlPad events */
#include "sched.h"
#include <windows.h>
extern ItemEnt* item_ent(int item);
extern int kobj_new_port(const char*name);
extern int kobj_new_node(int sub,int type,u32 size,const char*name);
extern void kobj_port_put(int port,int msg);
extern void kobj_reply_msg(int mi,u32 result);
extern int (*g_port_hook)(int portitem,int msgitem);
extern int g_trace;
extern int rt_headless(void);

static int g_broker, g_client_port, g_cfg_msg;
#define NMSG 6
static struct { int item; u32 buf; int busy; } g_ev[NMSG];
static u32 g_last_bits=0xffffffff;

#define B_DOWN 0x80000000u
#define B_UP 0x40000000u
#define B_RIGHT 0x20000000u
#define B_LEFT 0x10000000u
#define B_A 0x08000000u
#define B_B 0x04000000u
#define B_C 0x02000000u
#define B_START 0x01000000u
#define B_X 0x00800000u
#define B_RS 0x00400000u
#define B_LS 0x00200000u

/* scripted presses: SS_PRESS="3:start,5:a,..." (seconds:button, 250 ms pulse) */
static struct { double t; u32 b; } g_script[64]; static int g_nscript;
static void parse_script(void){
  const char*e=getenv("SS_PRESS"); if(!e) return; char buf[512]; strncpy(buf,e,511); buf[511]=0;
  for(char*tok=strtok(buf,",");tok&&g_nscript<64;tok=strtok(0,",")){
    double t=atof(tok); char*c=strchr(tok,':'); if(!c) continue; c++; u32 b=0;
    if(!strcasecmp(c,"start")) b=B_START; else if(!strcasecmp(c,"a")) b=B_A; else if(!strcasecmp(c,"b")) b=B_B; else if(!strcasecmp(c,"c")) b=B_C;
    else if(!strcasecmp(c,"up")) b=B_UP; else if(!strcasecmp(c,"down")) b=B_DOWN; else if(!strcasecmp(c,"left")) b=B_LEFT; else if(!strcasecmp(c,"right")) b=B_RIGHT;
    else if(!strcasecmp(c,"x")) b=B_X; else if(!strcasecmp(c,"ls")) b=B_LS; else if(!strcasecmp(c,"rs")) b=B_RS;
    g_script[g_nscript].t=t; g_script[g_nscript].b=b; g_nscript++; }
}
/* Mouse aim: the game only reads the joypad; its crosshair lives at globals+0xE0 (X) / +0xE4 (Y), clamped by the
   game to X 0x38..0x108, Y 0x1A..0xA6 (FUN_00213b68). We write it from the mouse position over the game image. */
#define AIM_X 0x2208dcu
#define AIM_Y 0x2208e0u
extern HWND video_hwnd(void);
extern int video_map(int cx,int cy,int*gx,int*gy);   /* client px -> 320x240 game px, 0 if outside the picture */
static int g_aim_offx=0, g_aim_offy=0;               /* crosshair value = game pixel + offset (measured) */
static int g_last_mx=-99999, g_last_my=-99999;
static void aim_write(int x,int y){
  if(x<0x38) x=0x38; if(x>0x108) x=0x108; if(y<0x1a) y=0x1a; if(y>0xa6) y=0xa6;
  wr32(AIM_X,(u32)x); wr32(AIM_Y,(u32)y);
}
static u32 read_mouse(void){
  HWND h=video_hwnd(); if(!h || GetForegroundWindow()!=h) return 0;
  POINT p; GetCursorPos(&p); ScreenToClient(h,&p);
  int gx,gy; if(!video_map(p.x,p.y,&gx,&gy)) return 0;
  if(p.x!=g_last_mx || p.y!=g_last_my){ g_last_mx=p.x; g_last_my=p.y; aim_write(gx+g_aim_offx, gy+g_aim_offy); }
  u32 b=0; if(GetAsyncKeyState(VK_LBUTTON)&0x8000) b|=B_A; if(GetAsyncKeyState(VK_RBUTTON)&0x8000) b|=B_B;
  return b;
}
static u32 read_pad(void){
  u32 b=0; double t=now_us()/1e6;
  for(int i=0;i<g_nscript;i++) if(t>=g_script[i].t && t<g_script[i].t+0.25) b|=g_script[i].b;
  { const char* at=getenv("SS_AIMTEST"); if(at){ int x1,y1,x2,y2; double ts; if(sscanf(at,"%lf,%d,%d,%d,%d",&ts,&x1,&y1,&x2,&y2)==5){ if(t<ts) aim_write(x1,y1); else aim_write(x2,y2); } } }
  if(!rt_headless()){
    HWND h=video_hwnd();
    if(h && GetForegroundWindow()==h){
      #define K(vk,bit) if(GetAsyncKeyState(vk)&0x8000) b|=bit
      K(VK_UP,B_UP);K(VK_DOWN,B_DOWN);K(VK_LEFT,B_LEFT);K(VK_RIGHT,B_RIGHT);K('W',B_UP);K('S',B_DOWN);K('A',B_LEFT);K('D',B_RIGHT);
      K('Z',B_A);K('X',B_B);K('C',B_C);K(VK_RETURN,B_START);K(VK_SPACE,B_X);K('Q',B_LS);K('E',B_RS);
      b|=read_mouse();
    }
  }
  return b;
}
static void send_event(u32 bits){
  if(!g_client_port) return;
  for(int i=0;i<NMSG;i++) if(!g_ev[i].busy){
    u32 b=g_ev[i].buf;
    wr32(b,3);                     /* EB_EventRecord */
    u32 f=b+4; wr32(f,36); wr32(f+4,0); wr32(f+8,(u32)(now_us()/1000)); wr32(f+12,0); wr8(f+16,3); wr8(f+17,0); wr8(f+18,0); wr8(f+19,1); wr8(f+20,1); wr32(f+24,0); wr32(f+28,bits); /* EventFrame header 28 + data */
    wr32(f+32,0);                  /* terminator frame */
    u32 m=item_ptr(g_ev[i].item); wr32(m+44,b); wr32(m+48,48); wr32(m+36,g_broker);
    g_ev[i].busy=1; wr8(m+11,1);
    kobj_port_put(g_client_port,g_ev[i].item); return; }
}
static void poll(void*a){
  (void)a; u32 bits=read_pad();
  if(getenv("SS_AIMTEST")) { static int k; if(((k++)&63)==0) fprintf(stderr,"[aim] x=%d y=%d\n",(int)rd32(AIM_X),(int)rd32(AIM_Y)); }
  if(bits!=g_last_bits){ g_last_bits=bits; send_event(bits); }
  ev_add(16667,poll,0);
}
static int hook(int portitem,int msgitem){
  if(portitem!=g_broker) return 0;
  u32 msg=item_ptr(msgitem);
  /* a returned event message? */
  for(int i=0;i<NMSG;i++) if(g_ev[i].item==msgitem){ g_ev[i].busy=0; return 1; }
  u32 data=rd32(msg+44); u32 flavor=rd32(data);
  if(flavor==1){ /* EB_Configure */
    g_client_port=rd32(msg+36); g_cfg_msg=msgitem;
    if(g_trace) fprintf(stderr,"[input] client configured, port %x\n",g_client_port);
    kobj_reply_msg(msgitem,0);
    g_last_bits=0xffffffff; send_event(0);
  }
  return 1;
}
void hle_input_init(void){
  g_broker=kobj_new_port("eventbroker"); g_port_hook=hook;
  for(int i=0;i<NMSG;i++){ g_ev[i].item=kobj_new_node(1,9,68,0); g_ev[i].buf=gm_alloc(128,0x100); }
  parse_script(); ev_add(16667,poll,0);
}
