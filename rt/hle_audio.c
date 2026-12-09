#include <math.h>
/* Audio folio replacement: items, knobs, sampler voices (varmono8 etc.), mixer8x2, waveOut output */
#include "sched.h"
#include <windows.h>
#include <mmsystem.h>
extern ItemEnt* item_ent(int item);
extern void hle_register(const HleEnt*,int);
extern int kobj_new_node(int sub,int type,u32 size,const char*name);
extern int g_trace;
#define H(n) static void h_##n(Cpu*c)
#define A(i) ARG(c,i)
enum { AT_TEMPLATE=1, AT_INSTR, AT_KNOB, AT_SAMPLE, AT_CUE, AT_ENV, AT_ATT, AT_TUNING, AT_PROBE };
static int g_log;
extern int rt_headless(void);

/* ---- audio clock: 240 Hz real time ---- */
static u32 audio_ticks(void){ return (u32)(now_us()*240/1000000); }
H(GetAudioTime){ RET(c,audio_ticks()); }
H(OwnAudioClock){ RET(c,0); }
H(SetAudioRate){ RET(c,0); }
H(SetAudioDuration){ RET(c,0); }
static int g_sleepid=0x7e000000;
typedef struct { int id; } SleepEv;
static void sleep_ev(void*a){ SleepEv*s=a; thr_wake_io(s->id); free(s); }
static void wait_us(u64 us){
  if(us==0){ thr_yield(); return; }
  SleepEv*s=malloc(sizeof *s); s->id=++g_sleepid; ev_add(us,sleep_ev,s);
  g_cur->waitio=s->id; g_cur->state=2; g_cur->waitbits=0; sched();
}
H(SleepUntilTime){ u32 t=A(1), n=audio_ticks(); if((s32)(t-n)>0) wait_us((u64)(t-n)*1000000/240); else thr_yield(); RET(c,0); }
H(SleepAudioTicks){ wait_us((u64)A(0)*1000000/240); RET(c,0); }
typedef struct { int cue; u32 sig; Thr*t; } CueEv;
static void cue_ev(void*a){ CueEv*e=a; thr_signal(e->t,e->sig); free(e); }
H(SignalAtTime){ int cue=A(0); u32 t=A(1); u32 cp=item_ptr(cue); if(!cp){ RET(c,-1); return; }
  CueEv*e=malloc(sizeof *e); e->cue=cue; e->sig=rd32(cp+36); e->t=g_cur; u32 n=audio_ticks();
  ev_add((s32)(t-n)>0?(u64)(t-n)*1000000/240:0,cue_ev,e); RET(c,0); }
H(GetCueSignal){ u32 cp=item_ptr(A(0)); RET(c,cp?rd32(cp+36):0); }

/* ---- instruments / voices ---- */
typedef struct {
  int used; int kind;                 /* 1 sampler, 2 mixer */
  int freq; int amp;                  /* knob values */
  int left[8], right[8];
  int started; u64 start_us; double phase0;
  int sample;                         /* sample item */
  int mixer, input;                   /* connected mixer instrument item + input idx */
  int width;                          /* bytes per sample (1/2) */
} Inst;
static Inst g_inst[4096];
static Inst* inst_of(int item){ ItemEnt*e=item_ent(item); if(!e||e->type!=AT_INSTR) return 0; return &g_inst[(e-g_items)&4095]; }
static int mk(int type,const char*nm){ return kobj_new_node(4,type,128,nm); }

static int new_inst(const char*tmpl){
  int it=mk(AT_INSTR,tmpl); Inst*in=inst_of(it); memset(in,0,sizeof *in); in->used=1; in->mixer=0;
  if(strstr(tmpl,"mixer")) in->kind=2; else in->kind=1;
  in->width=strstr(tmpl,"16")?2:1; in->freq=0x4000; in->amp=0x7fff;
  for(int i=0;i<8;i++){ in->left[i]=in->right[i]=0x7fff; }
  return it;
}
H(LoadInsTemplate){ if(g_log) fprintf(stderr,"[audio] LoadInsTemplate %s\n",gstr(A(0))); int it=mk(AT_TEMPLATE,gstr(A(0))); RET(c,it); }
H(LoadInstrument){ if(g_log) fprintf(stderr,"[audio] LoadInstrument %s\n",gstr(A(0))); RET(c,new_inst(gstr(A(0)))); }
H(AllocInstrument){ ItemEnt*t=item_ent(A(0)); if(g_log) fprintf(stderr,"[audio] AllocInstrument template=%s\n",t?t->name:"?"); RET(c,new_inst(t?t->name:"varmono8")); }
H(CreateInstrument){ ItemEnt*t=item_ent(A(0)); RET(c,new_inst(t?t->name:"varmono8")); }

H(GrabKnob){ int it=mk(AT_KNOB,gstr(A(1))); ItemEnt*e=item_ent(it); e->owner=(int)A(0); RET(c,it); }
H(TweakKnob){ ItemEnt*e=item_ent(A(0)); int v=(int)A(1);
  if(e){ Inst*in=inst_of(e->owner); const char*n=e->name;
    if(in){ if(!strcmp(n,"Frequency")) in->freq=v; else if(!strcmp(n,"Amplitude")) in->amp=v;
      else if(!strncmp(n,"LeftGain",8)) in->left[n[8]-'0'&7]=v; else if(!strncmp(n,"RightGain",9)) in->right[n[9]-'0'&7]=v; }
    if(g_log) fprintf(stderr,"[audio] Tweak %s=%d\n",n,v); }
  RET(c,0); }
H(ConnectInstruments){ /* (src,"Output",dst,"InputN") */
  Inst*src=inst_of(A(0)); Inst*dst=inst_of(A(2)); const char*dp=gstr(A(3));
  if(src&&dst&&dst->kind==2){ src->mixer=(int)A(2); src->input=(dp[0]=='I'&&dp[5]>='0'&&dp[5]<='7')?dp[5]-'0':0; }
  if(g_log) fprintf(stderr,"[audio] Connect %x -> %x.%s\n",A(0),A(2),dp); RET(c,0); }
H(DisconnectInstruments){ Inst*src=inst_of(A(0)); if(src) src->mixer=0; RET(c,0); }

/* samples */
/* sample info: frames + sustain/release loop (AF_TAG_FRAMES 24, SUSTAIN 31/32, RELEASE 33/34). No loop -> plays once */
typedef struct { u32 frames, sb, se, rb, re; } SmpInf;
static SmpInf g_smp[4096];
static SmpInf* smp_of(int item){ ItemEnt*e=item_ent(item); if(!e||e->type!=AT_SAMPLE) return 0; return &g_smp[(e-g_items)&4095]; }
static void smp_tags(SmpInf*si,u32 tp){ if(!si) return;
  while(tp){ u32 tag=rd32(tp); if(tag==0) break; if(tag==254){ tp=rd32(tp+4); continue; } if(tag==255){ tp+=8; continue; } u32 v=rd32(tp+4);
    if(tag==24) si->frames=v; else if(tag==31) si->sb=v; else if(tag==32) si->se=v; else if(tag==33) si->rb=v; else if(tag==34) si->re=v; tp+=8; } }
/* frame position for elapsed frames fp; returns -1 when a one-shot has ended */
static double smp_pos(SmpInf*si,double fp){
  u32 n=si->frames; if(!n) return -1;
  u32 lb=0,le=0; if(si->se>si->sb){ lb=si->sb; le=si->se; } else if(si->re>si->rb){ lb=si->rb; le=si->re; }
  if(le>n) le=n;
  if(le>lb){ if(fp<le) return fp; double L=le-lb; return lb+fmod(fp-lb,L); }
  return fp<n? fp : -1; }
static void log_tags(const char*what,u32 item,u32 tp){ if(!g_log) return; fprintf(stderr,"[audio] %s %x tags:",what,item);
  while(tp){ u32 tag=rd32(tp); if(tag==0) break; if(tag==254){ tp=rd32(tp+4); continue; } fprintf(stderr," %u=%x",tag,rd32(tp+4)); tp+=8; } fprintf(stderr,"\n"); }
H(MakeSample){ log_tags("MakeSample",A(0),A(1)); int it=mk(AT_SAMPLE,"sample"); ItemEnt*e=item_ent(it); e->aux=A(0); e->obj=(void*)(uintptr_t)gm_alloc(A(0)?A(0):16,0x100);
  { SmpInf*si=smp_of(it); memset(si,0,sizeof *si); si->frames=A(0); smp_tags(si,A(1)); }
  if(g_log) fprintf(stderr,"[audio] MakeSample %u bytes @%x\n",A(0),(u32)(uintptr_t)e->obj); RET(c,it); }
H(CreateSample){ RET(c,mk(AT_SAMPLE,"sample")); }
H(LoadSample){ RET(c,mk(AT_SAMPLE,gstr(A(0)))); }
H(GetAudioItemInfo){ ItemEnt*e=item_ent(A(0)); u32 tp=A(1);
  while(tp){ u32 tag=rd32(tp); if(tag==0) break; if(tag==254){ tp=rd32(tp+4); continue; } if(tag==255){ tp+=8; continue; }
    if(e&&e->type==AT_SAMPLE){ if(tag==36) wr32(tp+4,(u32)(uintptr_t)e->obj); else if(tag==35||tag==24) wr32(tp+4,e->aux); else if(tag==23||tag==22) wr32(tp+4,1); }
    tp+=8; }
  RET(c,0); }
H(SetAudioItemInfo){ log_tags("SetAudioItemInfo",A(0),A(1)); smp_tags(smp_of(A(0)),A(1)); RET(c,0); }
H(AttachSample){ if(g_log) fprintf(stderr,"[audio] AttachSample ins=%x smp=%x hook=%s\n",A(0),A(1),A(2)?gstr(A(2)):"-"); /* (instrument, sample, fifo?) */ int it=mk(AT_ATT,"att"); ItemEnt*e=item_ent(it); e->owner=(int)A(0); e->aux=A(1);
  Inst*in=inst_of(A(0)); if(in) in->sample=(int)A(1); RET(c,it); }
H(CreateAttachment){ RET(c,mk(AT_ATT,"att")); }
H(StartInstrument){ Inst*in=inst_of(A(0)); if(g_log) fprintf(stderr,"[audio] %llu Start %x in=%p sample=%x freq=%d amp=%d mixer=%x input=%d tags=%x\n",(unsigned long long)(now_us()/1000),A(0),(void*)in,in?in->sample:0,in?in->freq:0,in?in->amp:0,in?in->mixer:0,in?in->input:0,A(1)); if(in){ in->started=1; in->start_us=now_us(); } RET(c,0); }
H(StopInstrument){ Inst*in=inst_of(A(0)); if(g_log) fprintf(stderr,"[audio] %llu Stop %x\n",(unsigned long long)(now_us()/1000),A(0)); if(in) in->started=0; RET(c,0); }
H(WhereAttachment){ ItemEnt*e=item_ent(A(0)); u32 pos=0;
  if(e){ Inst*in=inst_of(e->owner); SmpInf*si=smp_of((int)e->aux);
    if(in&&in->started&&si&&si->frames){ double rate=in->freq/32768.0*44100.0; u64 el=now_us()-in->start_us; double p=smp_pos(si,(double)el*rate/1e6); pos=p<0? si->frames : (u32)p; } }
  RET(c,pos); }
H(Zero){ RET(c,0); }
H(DetachSample){ ItemEnt*e=item_ent(A(0)); if(e&&e->type==AT_ATT){ Inst*in=inst_of(e->owner); if(in){ in->started=0; in->sample=0; } } RET(c,0); }
H(DeleteInstrument){ Inst*in=inst_of(A(0)); if(in){ in->started=0; in->sample=0; in->used=0; } RET(c,0); }

/* ---- output: waveOut 44100 stereo 16-bit, ring of 4 buffers ---- */
#define OUT_FRAMES 1024
static void mix_block(s16*out,int frames,u64 t0_us){
  static int act[4096]; int na=0; static int solo=-2; if(solo==-2) solo=getenv("AUDIO_SOLO")?(int)strtol(getenv("AUDIO_SOLO"),0,16):-1;
  for(int k=1;k<4096;k++){ Inst*in=&g_inst[k]; if(in->used&&in->kind==1&&in->started&&in->sample){ if(solo>=0 && (int)(&g_items[k]-g_items)!=((solo-0x100)/3)) continue; act[na++]=k; } }
  for(int i=0;i<frames;i++){
    double l=0,r=0; u64 t=t0_us+(u64)i*1000000/44100;
    for(int ai=0;ai<na;ai++){ Inst*in=&g_inst[act[ai]];
      ItemEnt*sm=item_ent(in->sample); if(!sm||!sm->obj) continue; SmpInf*si=smp_of(in->sample); if(!si) continue;
      double rate=in->freq/32768.0*44100.0; u64 el=t>in->start_us?t-in->start_us:0; double fp=(double)el*rate/1e6;
      double p0=smp_pos(si,fp); if(p0<0) continue;                 /* one-shot finished: silent */
      u32 pos=(u32)p0; double fr=p0-(double)pos; double p1=smp_pos(si,(double)(u64)fp+1.0);
      u32 bs=(u32)(uintptr_t)sm->obj; double s0=(s8)g_mem[(bs+pos)&(MEM_SIZE-1)], s1=p1<0? s0 : (s8)g_mem[(bs+(u32)p1)&(MEM_SIZE-1)];
      double v=s0+(s1-s0)*fr; double a=v/128.0*(in->amp/32768.0);
      Inst*mx=in->mixer?inst_of(in->mixer):0; double gl=1,gr=1; if(mx){ gl=mx->left[in->input&7]/32768.0; gr=mx->right[in->input&7]/32768.0; }
      l+=a*gl; r+=a*gr; }
    if(l>1) l=1; if(l<-1) l=-1; if(r>1) r=1; if(r<-1) r=-1;
    out[2*i]=(s16)(l*32767); out[2*i+1]=(s16)(r*32767);
  }
}
static DWORD WINAPI wav_thread(LPVOID u){
  (void)u; FILE*f=fopen(getenv("SS_WAV"),"wb"); if(!f) return 0; u8 hd[44]={0}; fwrite(hd,1,44,f); static s16 b[OUT_FRAMES*2]; u32 total=0;
  u64 next=now_us();
  for(;;){ while(now_us()<next) Sleep(2); mix_block(b,OUT_FRAMES,next); fwrite(b,4,OUT_FRAMES,f); fflush(f); total+=OUT_FRAMES*4; next+=(u64)OUT_FRAMES*1000000/44100;
    long pos=ftell(f); fseek(f,0,SEEK_SET); u32 sz=total+36; memcpy(hd,"RIFF",4); memcpy(hd+4,&sz,4); memcpy(hd+8,"WAVEfmt ",8); u32 fl=16; memcpy(hd+16,&fl,4); u16 fm=1,ch=2; memcpy(hd+20,&fm,2); memcpy(hd+22,&ch,2); u32 sr=44100,br=44100*4; memcpy(hd+24,&sr,4); memcpy(hd+28,&br,4); u16 ba=4,bp=16; memcpy(hd+32,&ba,2); memcpy(hd+34,&bp,2); memcpy(hd+36,"data",4); memcpy(hd+40,&total,4); fwrite(hd,1,44,f); fseek(f,pos,SEEK_SET); }
  return 0;
}
/* live output: WASAPI shared mode, event driven. Mix right at the clock (the game refills its sample ring just behind the play position) */
#define COBJMACROS
#include <initguid.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
DEFINE_GUID(SS_CLSID_MMDevEnum,0xBCDE0395,0xE52F,0x467C,0x8E,0x3D,0xC4,0x57,0x92,0x91,0x69,0x2E);
DEFINE_GUID(SS_IID_MMDevEnum,0xA95664D2,0x9614,0x4F35,0xA7,0x46,0xDE,0x8D,0xB6,0x36,0x17,0xE6);
DEFINE_GUID(SS_IID_AudioClient,0x1CB9AD4C,0xDBFA,0x4C32,0xB1,0x78,0xC2,0xF5,0x68,0xA7,0x03,0xB2);
DEFINE_GUID(SS_IID_RenderClient,0xF294ACFC,0x3146,0x4483,0xA7,0xBF,0xAD,0xDC,0xA7,0xC2,0x60,0xE2);
DEFINE_GUID(SS_IID_SimpleVol,0x87CE5498,0x68D6,0x44E5,0x92,0x15,0x6D,0xA4,0x7E,0xF8,0x83,0xD8);
static DWORD WINAPI audio_thread(LPVOID u){
  (void)u; CoInitializeEx(0,COINIT_MULTITHREADED);
  IMMDeviceEnumerator*en=0; IMMDevice*dev=0; IAudioClient*ac=0; IAudioRenderClient*rc=0;
  if(FAILED(CoCreateInstance(&SS_CLSID_MMDevEnum,0,CLSCTX_ALL,&SS_IID_MMDevEnum,(void**)&en))) return 0;
  if(FAILED(IMMDeviceEnumerator_GetDefaultAudioEndpoint(en,eRender,eConsole,&dev))) return 0;
  if(FAILED(IMMDevice_Activate(dev,&SS_IID_AudioClient,CLSCTX_ALL,0,(void**)&ac))) return 0;
  WAVEFORMATEX wf; memset(&wf,0,sizeof wf); wf.wFormatTag=WAVE_FORMAT_PCM; wf.nChannels=2; wf.nSamplesPerSec=44100; wf.wBitsPerSample=16; wf.nBlockAlign=4; wf.nAvgBytesPerSec=44100*4;
  HANDLE ev=CreateEventA(0,0,0,0);
  if(FAILED(IAudioClient_Initialize(ac,AUDCLNT_SHAREMODE_SHARED,AUDCLNT_STREAMFLAGS_EVENTCALLBACK|0x80000000u|0x08000000u,200000,0,&wf,0))) return 0;   /* 20ms buffer; AUTOCONVERTPCM|SRC_DEFAULT_QUALITY */
  IAudioClient_SetEventHandle(ac,ev);
  UINT32 bufn=0; IAudioClient_GetBufferSize(ac,&bufn);
  IAudioClient_GetService(ac,&SS_IID_RenderClient,(void**)&rc);
  int atest=getenv("SS_AUDIO_TEST")!=0;
  if(atest){ ISimpleAudioVolume*sv=0; if(SUCCEEDED(IAudioClient_GetService(ac,&SS_IID_SimpleVol,(void**)&sv))) ISimpleAudioVolume_SetMasterVolume(sv,0.0f,0); }
  FILE*lf=atest?fopen(getenv("SS_AUDIO_TEST"),"wb"):0;
  static s16 tmp[8192*2];
  u64 tcur=now_us(); u64 frames_done=0; u64 t0=now_us(); u64 tlog=t0; int under=0;
  { BYTE*d; if(SUCCEEDED(IAudioRenderClient_GetBuffer(rc,bufn,&d))) IAudioRenderClient_ReleaseBuffer(rc,bufn,AUDCLNT_BUFFERFLAGS_SILENT); }
  IAudioClient_Start(ac);
  for(;;){
    WaitForSingleObject(ev,100);
    UINT32 pad=0; IAudioClient_GetCurrentPadding(ac,&pad); UINT32 n=bufn-pad; if(n>8192) n=8192; if(!n) continue;
    if(pad==0) under++;
    u64 now=now_us(); if(tcur+30000<now||tcur>now+30000) tcur=now;     /* resync after a stall */
    mix_block(tmp,(int)n,tcur); tcur+=(u64)n*1000000/44100;
    BYTE*d; if(SUCCEEDED(IAudioRenderClient_GetBuffer(rc,n,&d))){ memcpy(d,tmp,(size_t)n*4); IAudioRenderClient_ReleaseBuffer(rc,n,0); }
    if(lf){ fwrite(tmp,4,n,lf); fflush(lf); } frames_done+=n;
    if(atest&&now-tlog>2000000){ fprintf(stderr,"[audiotest] frames=%llu (%.2fs of %.2fs) underruns=%d tcur-now=%lld us pad=%u buf=%u\n",(unsigned long long)frames_done,frames_done/44100.0,(now-t0)/1e6,under,(long long)tcur-(long long)now,pad,bufn); tlog=now; }
  }
  return 0;
}

static const HleEnt tab[]={
 {"GetAudioTime",h_GetAudioTime},{"OwnAudioClock",h_OwnAudioClock},{"SetAudioRate",h_SetAudioRate},{"SetAudioDuration",h_SetAudioDuration},
 {"SleepUntilTime",h_SleepUntilTime},{"SleepAudioTicks",h_SleepAudioTicks},{"SignalAtTime",h_SignalAtTime},{"GetCueSignal",h_GetCueSignal},
 {"LoadInsTemplate",h_LoadInsTemplate},{"LoadInstrument",h_LoadInstrument},{"AllocInstrument",h_AllocInstrument},{"CreateInstrument",h_CreateInstrument},
 {"MakeSample",h_MakeSample},{"CreateSample",h_CreateSample},{"LoadSample",h_LoadSample},{"GrabKnob",h_GrabKnob},{"AttachSample",h_AttachSample},
 {"CreateAttachment",h_CreateAttachment},{"ConnectInstruments",h_ConnectInstruments},{"DisconnectInstruments",h_DisconnectInstruments},
 {"TweakKnob",h_TweakKnob},{"StartInstrument",h_StartInstrument},{"StopInstrument",h_StopInstrument},{"ReleaseInstrument",h_StopInstrument},{"WhereAttachment",h_WhereAttachment},
 {"DetachSample",h_DetachSample},{"DeleteInstrument",h_DeleteInstrument},{"DebugSample",h_Zero},{"GetNumKnobs",h_Zero},{"GetKnobName",h_Zero},{"UnloadSample",h_Zero},{"ScanSample",h_Zero},{"DSPGetRsrcAlloc",h_Zero},{"GetAudioRate",h_Zero},{"GetAudioDuration",h_Zero},{"DisownAudioClock",h_Zero},{"DSPGetInsRsrcUsed",h_Zero},{"DSPGetTotalRsrcUsed",h_Zero},{"UnloadInsTemplate",h_Zero},{"UnloadInstrument",h_Zero},{"DefineInsTemplate",h_Zero},{"GetMasterTuning",h_Zero},{"CreateTuning",h_Zero},{"DeleteTuning",h_Zero},{"AttachEnvelope",h_Zero},{"DetachEnvelope",h_Zero},{"CreateEnvelope",h_Zero},{"DeleteEnvelope",h_Zero},{"LoadSampleHere",h_Zero},{"CreateDelayLine",h_Zero},{"DeleteDelayLine",h_Zero},{"DefineSampleHere",h_Zero},{"CreateInsTemplate",h_Zero},{"GetAudioFolioInfo",h_Zero},{"CreateProbe",h_Zero},{"DeleteProbe",h_Zero},
 {"GetAudioItemInfo",h_GetAudioItemInfo},{"SetAudioItemInfo",h_SetAudioItemInfo},{"TuneInstrument",h_Zero},{"TuneInsTemplate",h_Zero},
};
void hle_audio_init(void){
  hle_register(tab,sizeof tab/sizeof tab[0]); g_log=getenv("AUDIO_LOG")!=0;
  if(getenv("SS_WAV")) CreateThread(0,0,wav_thread,0,0,0); else if(!rt_headless()||getenv("SS_AUDIO_TEST")) CreateThread(0,0,audio_thread,0,0,0);
}
