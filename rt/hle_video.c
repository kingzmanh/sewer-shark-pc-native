/* Window + presentation of the 3DO frame buffer (1:5:5:5, row-pair interleaved) */
#include "sched.h"
#include <windows.h>
extern u32 gfx_front(int*w,int*h); extern const u8* gfx_snapshot(int*w,int*h); extern int gfx_xhair(const u16**spr,int*x,int*y);
#include <dwmapi.h>
extern int rt_headless(void);
static HWND g_hwnd; static volatile int g_quit;
static u32 g_pix[640*480];
static int g_full; static WINDOWPLACEMENT g_wpl;
static volatile int g_vx,g_vy,g_vw,g_vh,g_gw=320,g_gh=240;   /* letterboxed picture rect in client px + game size */
HWND video_hwnd(void){ return g_hwnd; }
int video_map(int cx,int cy,int*gx,int*gy){ int w=g_vw,h=g_vh; if(w<=0||h<=0) return 0;
  if(cx<g_vx||cy<g_vy||cx>=g_vx+w||cy>=g_vy+h) return 0; *gx=(cx-g_vx)*g_gw/w; *gy=(cy-g_vy)*g_gh/h; return 1; }
static void toggle_full(HWND h){
  if(!g_full){ g_wpl.length=sizeof g_wpl; GetWindowPlacement(h,&g_wpl); SetWindowLong(h,GWL_STYLE,WS_POPUP|WS_VISIBLE);
    MONITORINFO mi={sizeof mi}; GetMonitorInfo(MonitorFromWindow(h,MONITOR_DEFAULTTONEAREST),&mi);
    SetWindowPos(h,HWND_TOP,mi.rcMonitor.left,mi.rcMonitor.top,mi.rcMonitor.right-mi.rcMonitor.left,mi.rcMonitor.bottom-mi.rcMonitor.top,SWP_FRAMECHANGED); g_full=1; ShowCursor(0);
  } else { SetWindowLong(h,GWL_STYLE,WS_OVERLAPPEDWINDOW|WS_VISIBLE); SetWindowPlacement(h,&g_wpl); SetWindowPos(h,0,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOZORDER|SWP_FRAMECHANGED); g_full=0; ShowCursor(1); }
}
static LRESULT CALLBACK wp(HWND h,UINT m,WPARAM w,LPARAM l){
  if(m==WM_CLOSE||m==WM_DESTROY){ ExitProcess(0); }
  if(m==WM_KEYDOWN && w==VK_ESCAPE){ ExitProcess(0); }
  if(m==WM_KEYDOWN && (w==VK_F11 || (w==VK_RETURN && (GetKeyState(VK_MENU)&0x8000)))){ toggle_full(h); return 0; }
  if(m==WM_SYSKEYDOWN && w==VK_RETURN){ toggle_full(h); return 0; }
  if(m==WM_ERASEBKGND) return 1;
  if(m==WM_SETCURSOR && LOWORD(l)==HTCLIENT){ POINT p; GetCursorPos(&p); ScreenToClient(h,&p); int gx,gy; if(video_map(p.x,p.y,&gx,&gy)){ SetCursor(0); return 1; } }
  return DefWindowProcA(h,m,w,l);
}
static void convert(const u8* fb,int w,int h){
  if(w>640) w=640; if(h>480) h=480;
  for(int y=0;y<h;y++) for(int x=0;x<w;x++){
    u32 a=(u32)(((y>>1)*w*4)+((y&1)<<1)+(x<<2));
    u32 p=(fb[a]<<8)|fb[a+1];
    u32 r=(p>>10)&31,gg=(p>>5)&31,b=p&31; r=(r<<3)|(r>>2); gg=(gg<<3)|(gg>>2); b=(b<<3)|(b>>2);
    g_pix[y*w+x]=(r<<16)|(gg<<8)|b;
  }
}
static DWORD WINAPI vthread(LPVOID u){
  (void)u; WNDCLASSA wc; memset(&wc,0,sizeof wc); wc.lpfnWndProc=wp; wc.hInstance=GetModuleHandleA(0); wc.lpszClassName="SSWnd"; wc.hCursor=LoadCursorA(0,IDC_ARROW); wc.hIcon=LoadIconA(wc.hInstance,MAKEINTRESOURCEA(1));
  RegisterClassA(&wc);
  RECT r={0,0,960,720}; AdjustWindowRect(&r,WS_OVERLAPPEDWINDOW,0);
  g_hwnd=CreateWindowA("SSWnd","Sewer Shark (3DO native port)",WS_OVERLAPPEDWINDOW|(rt_headless()?0:WS_VISIBLE),100,50,r.right-r.left,r.bottom-r.top,0,0,wc.hInstance,0);
  if(rt_headless()){   /* headless test mode: never show; optionally dump the frame buffer as BMP */
    const char* dp=getenv("SS_DUMP"); int n=0;
    int dms=getenv("SS_DUMPMS")?atoi(getenv("SS_DUMPMS")):1000;
    for(;;){ Sleep(dms); int w,h; const u8* fb=gfx_snapshot(&w,&h); if(!dp||!fb) continue; convert(fb,w,h);
      { const u16* spr; int gx,gy; int xs=gfx_xhair(&spr,&gx,&gy); for(int j=0;j<xs;j++) for(int i=0;i<xs;i++){ u16 c=spr[j*xs+i]; int X=gx-32+i, Y=gy-32+j; if(!c||X<0||Y<0||X>=w||Y>=h) continue; u32 r=(c>>10)&31,g=(c>>5)&31,b=c&31; g_pix[Y*w+X]=(((r<<3)|(r>>2))<<16)|(((g<<3)|(g>>2))<<8)|((b<<3)|(b>>2)); } }
      char fn[600]; snprintf(fn,sizeof fn,"%s/frame%03d.bmp",dp,n++%1000); FILE*f=fopen(fn,"wb"); if(!f) continue;
      u32 sz=54+w*h*4; u8 hd[54]={'B','M'}; memcpy(hd+2,&sz,4); u32 off=54; memcpy(hd+10,&off,4); u32 bs=40; memcpy(hd+14,&bs,4); memcpy(hd+18,&w,4); int nh=-h; memcpy(hd+22,&nh,4); hd[26]=1; hd[28]=32;
      fwrite(hd,1,54,f); fwrite(g_pix,4,(size_t)w*h,f); fclose(f); } }
  /* visible: compose the game frame + the crosshair (at the mouse, window resolution) into a window-sized DIB, vsynced via DwmFlush */
  timeBeginPeriod(1);
  HDC mdc=0; HBITMAP mbm=0; u32* mbits=0; int mw=0, mh=0; int lastk=-1; int lpx=-99999, lpy=-99999, lw=0, lh=0;
  for(;;){
    if(FAILED(DwmFlush())) Sleep(4);
    MSG m; while(PeekMessageA(&m,0,0,0,PM_REMOVE)){ TranslateMessage(&m); DispatchMessageA(&m); }
    int w,h; const u8* fb=gfx_snapshot(&w,&h); if(!fb) continue;
    extern int gfx_snap_index(void); int k=gfx_snap_index();
    if(k!=lastk){ convert(fb,w,h); }
    RECT cr; GetClientRect(g_hwnd,&cr); int dw=cr.right, dh=cr.bottom; if(dw<=0||dh<=0) continue;
    int tw=dh*4/3, th=dh; if(tw>dw){ tw=dw; th=dw*3/4; } int ox=(dw-tw)/2, oy=(dh-th)/2;
    g_vx=ox; g_vy=oy; g_vw=tw; g_vh=th; g_gw=w; g_gh=h;
    /* crosshair position in window px: the mouse (clamped to the game's limits) or the game's own position */
    const u16* spr; int gxp,gyp; int xs=gfx_xhair(&spr,&gxp,&gyp);
    double fx=ox+(gxp+0.5)*tw/(double)w, fy=oy+(gyp+0.5)*th/(double)h;
    if(xs && GetForegroundWindow()==g_hwnd){ POINT p; GetCursorPos(&p); ScreenToClient(g_hwnd,&p); int t1,t2;
      if(video_map(p.x,p.y,&t1,&t2)){ double lx0=ox+0x38*tw/(double)w, lx1=ox+0x108*tw/(double)w, ly0=oy+0x1a*th/(double)h, ly1=oy+0xa6*th/(double)h;
        fx=p.x<lx0?lx0:p.x>lx1?lx1:p.x; fy=p.y<ly0?ly0:p.y>ly1?ly1:p.y; } }
    int px=xs?(int)fx:-99999, py=xs?(int)fy:-99999;
    if(k==lastk && px==lpx && py==lpy && dw==lw && dh==lh) continue;
    lastk=k; lpx=px; lpy=py; lw=dw; lh=dh;
    if(dw!=mw||dh!=mh){ if(mbm){ DeleteObject(mbm); DeleteDC(mdc); } HDC wdc=GetDC(g_hwnd); mdc=CreateCompatibleDC(wdc); ReleaseDC(g_hwnd,wdc);
      BITMAPINFO mb; memset(&mb,0,sizeof mb); mb.bmiHeader.biSize=sizeof mb.bmiHeader; mb.bmiHeader.biWidth=dw; mb.bmiHeader.biHeight=-dh; mb.bmiHeader.biPlanes=1; mb.bmiHeader.biBitCount=32; mb.bmiHeader.biCompression=BI_RGB;
      mbm=CreateDIBSection(mdc,&mb,DIB_RGB_COLORS,(void**)&mbits,0,0); SelectObject(mdc,mbm); mw=dw; mh=dh; }
    memset(mbits,0,(size_t)dw*dh*4);
    BITMAPINFO bi; memset(&bi,0,sizeof bi); bi.bmiHeader.biSize=sizeof bi.bmiHeader; bi.bmiHeader.biWidth=w; bi.bmiHeader.biHeight=-h; bi.bmiHeader.biPlanes=1; bi.bmiHeader.biBitCount=32; bi.bmiHeader.biCompression=BI_RGB;
    SetStretchBltMode(mdc,COLORONCOLOR); StretchDIBits(mdc,ox,oy,tw,th,0,0,w,h,g_pix,&bi,DIB_RGB_COLORS,SRCCOPY); GdiFlush();
    if(xs){ double sc=tw/(double)w; double x0=fx-32*sc, y0=fy-32*sc;
      for(int j=0;j<xs;j++) for(int i=0;i<xs;i++){ u16 c=spr[j*xs+i]; if(!c) continue;
        u32 r=(c>>10)&31,g=(c>>5)&31,b=c&31; u32 col=(((r<<3)|(r>>2))<<16)|(((g<<3)|(g>>2))<<8)|((b<<3)|(b>>2));
        int ax=(int)(x0+i*sc), bx=(int)(x0+(i+1)*sc), ay=(int)(y0+j*sc), by=(int)(y0+(j+1)*sc);
        if(ax<ox) ax=ox; if(ay<oy) ay=oy; if(bx>ox+tw) bx=ox+tw; if(by>oy+th) by=oy+th;
        for(int yy=ay;yy<by;yy++) for(int xx=ax;xx<bx;xx++) mbits[(size_t)yy*dw+xx]=col; } }
    HDC dc=GetDC(g_hwnd); BitBlt(dc,0,0,dw,dh,mdc,0,0,SRCCOPY); ReleaseDC(g_hwnd,dc);
  }
  return 0;
}
void video_init(void){ CreateThread(0,0,vthread,0,0,0); }
