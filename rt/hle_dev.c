/* Devices (timer, cd-rom, file system) and non-kernel folios (graphics, audio, math, file) */
#include "sched.h"
#include <windows.h>
#include "info.h"
extern ItemEnt* item_ent(int item);
extern void io_complete(int ior,int err,int actual);
extern void hle_register(const HleEnt*,int);
extern int g_trace;
#define IO_INFO 52
#define H(n) static void h_##n(Cpu*c)
#define A(i) ARG(c,i)

const char* g_datadir="extracted";
static int dev_item(const char*name){ return item_new(15,0,name); }

typedef struct { int ior; } IoDone;
static void ev_done(void* a){ int ior=((IoDone*)a)->ior; io_complete(ior,0,(int)rd32(item_ptr(ior)+84)); free(a); }
static void io_later(int ior,u64 us){ IoDone*d=malloc(sizeof *d); d->ior=ior; ev_add(us,ev_done,d); }

/* ---- raw disc image (MODE1/2352 .bin) with Opera FS ---- */
static FILE* g_bin; static int g_secsz=2352, g_secoff=16;
typedef struct { char path[96]; u32 lba, len; } DiscFile;
static DiscFile g_files[512]; static int g_nfiles;
static u32 be32f(const u8*b){ return (b[0]<<24)|(b[1]<<16)|(b[2]<<8)|b[3]; }
static int disc_sector(u32 lba,u8*out){ if(fseeko64(g_bin,(long long)lba*g_secsz+g_secoff,SEEK_SET)) return 0; return fread(out,1,2048,g_bin)==2048; }
static void disc_walk(u32 lba,const char*prefix,int depth){
  u8 blk[2048]; u32 cur=lba; if(depth>8) return;
  for(int guard=0;guard<64;guard++){
    if(!disc_sector(cur,blk)) return; s32 nxt=(s32)be32f(blk); u32 first=be32f(blk+16);
    for(u32 o=first;o+72<=2048;){
      u32 fl=be32f(blk+o), kind=fl&0xff, blen=be32f(blk+o+16); char name[40]; memcpy(name,blk+o+32,32); name[32]=0;
      u32 last=be32f(blk+o+64), cp0=be32f(blk+o+68);
      if(kind==2 && g_nfiles<512){ snprintf(g_files[g_nfiles].path,96,"%s%s",prefix,name); g_files[g_nfiles].lba=cp0; g_files[g_nfiles].len=blen; g_nfiles++; }
      else if(kind==7){ char np[96]; snprintf(np,96,"%s%s/",prefix,name); disc_walk(cp0,np,depth+1); }
      if(fl&0x80000000u) break; o+=68+4*(last+1);
    }
    if(nxt==-1) break; cur=lba+nxt;
  }
}
static int disc_open(const char*path){
  char p2[600]; strncpy(p2,path,599); p2[599]=0; char*dot=strrchr(p2,'.'); if(dot&&!strcasecmp(dot,".cue")){ strcpy(dot,".bin"); }
  g_bin=fopen(p2,"rb"); if(!g_bin) return 0;
  /* raw 2352-byte MODE1 sectors (.bin), plain 2048-byte sectors (.iso), or MODE2 raw */
  static const int fmt[3][2]={{2352,16},{2048,0},{2352,24}}; u8 v[2048]; int ok=0;
  for(int i=0;i<3&&!ok;i++){ g_secsz=fmt[i][0]; g_secoff=fmt[i][1]; ok=disc_sector(0,v)&&v[0]==1&&!memcmp(v+1,"ZZZZZ",5); }
  if(!ok){ fclose(g_bin); g_bin=0; return 0; }
  g_nfiles=0; u32 root=be32f(v+100); disc_walk(root,"",0); return 1;
}

static DiscFile* disc_find(const char*q){ for(int i=0;i<g_nfiles;i++) if(!strcasecmp(g_files[i].path,q)) return &g_files[i]; return 0; }
static size_t disc_read(DiscFile*f,u32 byteoff,u8*dst,size_t len){
  size_t done=0; u8 sec[2048];
  while(done<len && byteoff+done<f->len){ u32 off=byteoff+(u32)done; u32 lba=f->lba+off/2048; u32 so=off%2048; if(!disc_sector(lba,sec)) break;
    size_t n=2048-so; if(n>len-done) n=len-done; if(byteoff+done+n>f->len) n=f->len-(byteoff+done); memcpy(dst+done,sec+so,n); done+=n; }
  return done;
}
int disc_init(const char*path){ return disc_open(path); }

/* ---- file system folio ---- */
static int open_file(const char*path){
  char full[600]; const char*q=path;
  if(!strncmp(q,"$boot/",6)) q+=6; else if(!strncmp(q,"/CD-ROM/",8)||!strncmp(q,"/cd-rom/",8)) q+=8;
  else if(q[0]=='/'){ q++; const char*sl=strchr(q,'/'); if(sl) q=sl+1; }
  if(g_bin){ DiscFile*df=disc_find(q); if(!df){ if(getenv("HLE_MISS")||g_trace) fprintf(stderr,"[file] disc open failed: %s\n",path); return -1; }
    int it=item_new(15,0,path); item_ent(it)->obj=df; item_ent(it)->aux=0xD15C; return it; }
  snprintf(full,sizeof full,"%s/%s",g_datadir,q);
  FILE*f=fopen(full,"rb");
  if(!f){ if(getenv("HLE_MISS")||g_trace) fprintf(stderr,"[file] open failed: %s (%s)\n",path,full); return -1; }
  int it=item_new(15,0,path); item_ent(it)->obj=f; item_ent(it)->aux=0xF11E; return it;
}
H(OpenDiskFile){ RET(c,open_file(gstr(A(0)))); }
H(CloseDiskFile){ ItemEnt*e=item_ent(A(0)); if(e&&e->aux==0xD15C){ e->used=0; RET(c,0); return; } if(e&&e->obj){ fclose((FILE*)e->obj); e->obj=0; e->used=0; } RET(c,0); }
static const HleEnt ftab[]={{"OpenDiskFile",h_OpenDiskFile},{"CloseDiskFile",h_CloseDiskFile}};

int dev_send(Cpu*c,int ior,int devtype){
  u32 p=item_ptr(ior); u8 cmd=rd8(p+IO_INFO);
  ItemEnt*d=item_ent(devtype);
  const char*dn=d?d->name:"?";
  if(g_trace) fprintf(stderr,"[dev] %s cmd=%d ior=%x\n",dn,cmd,ior);
  if(d && d->aux==0xD15C && d->obj){
    DiscFile*df=(DiscFile*)d->obj;
    if(cmd==1){ u32 buf=rd32(p+IO_INFO+24), len=rd32(p+IO_INFO+28); u32 off=(u32)((s32)rd32(p+IO_INFO+12))*2048u;
      if(getenv("DISC_LOG")) fprintf(stderr,"[disc] %llu read off=%u len=%u buf=%x\n",(unsigned long long)(now_us()/1000),off,len,buf);
      size_t n=disc_read(df,off,g_mem+(buf&(MEM_SIZE-1)),len); wr32(p+84,(u32)n); io_later(ior,500+(u64)n/20); return 0; }
    if(cmd==2){ u32 buf=rd32(p+IO_INFO+24); memset(g_mem+(buf&(MEM_SIZE-1)),0,48); wr32(buf+4,48); wr32(buf+8,2048); wr32(buf+12,(df->len+2047)/2048); wr32(buf+44,df->len); wr32(p+84,48); io_later(ior,100); return 0; }
  }
  if(d && d->aux==0xF11E && d->obj){
    FILE*f=(FILE*)d->obj;
    if(cmd==1){ /* CMD_READ: offset in blocks */
      u32 buf=rd32(p+IO_INFO+24), len=rd32(p+IO_INFO+28); long long off=(long long)(s32)rd32(p+IO_INFO+12)*2048;
      if(g_trace) fprintf(stderr,"[file] read off=%lld buf=%x len=%u opt=%x\n",off,buf,len,rd32(p+IO_INFO+4));
      fseek(f,(long)off,SEEK_SET); size_t n=fread(g_mem+(buf&(MEM_SIZE-1)),1,len,f);
      wr32(p+84,(u32)n); io_later(ior,500+(u64)n/20); return 0;
    }
    if(cmd==2){ /* CMD_STATUS */
      u32 buf=rd32(p+IO_INFO+24); long cur=ftell(f); fseek(f,0,SEEK_END); long sz=ftell(f); fseek(f,cur,SEEK_SET);
      memset(g_mem+(buf&(MEM_SIZE-1)),0,48);
      wr32(buf+4,48); wr32(buf+8,2048); wr32(buf+12,(u32)((sz+2047)/2048)); wr32(buf+44,(u32)sz);
      wr32(p+84,48); io_later(ior,100); return 0;
    }
  }
  if(d && !strcasecmp(d->name,"SPORT")){
    u32 sb=rd32(p+IO_INFO+16), sl=rd32(p+IO_INFO+20), rb=rd32(p+IO_INFO+24), rl=rd32(p+IO_INFO+28);
    u8*m=g_mem; u32 M=MEM_SIZE-1;
    { extern u32 gfx_front(int*,int*); int fw,fh; u32 ff=gfx_front(&fw,&fh); if(getenv("FRONT_LOG")) fprintf(stderr,"[sport] cmd %d dst=%x len=%x src=%x front=%x%s\n",cmd,rb,rl,sb,ff,(rb>=ff&&rb<ff+fw*fh*2)?"  <-- INTO DISPLAYED":""); }
    if(cmd==5){ if(rl) memmove(m+(rb&M),m+(sb&M),rl); }
    else if(cmd==4){ for(u32 o=0;o<rl;o+=2048) memmove(m+((rb+o)&M),m+(sb&M),(rl-o<2048)?(rl-o):2048); }
    else { u32 v=rd32(p+IO_INFO+12); for(u32 o=0;o+4<=rl;o+=4) wr32(rb+o,v); }   /* FLASHWRITE: fill with value */
    wr32(p+84,rl); io_later(ior,50); return 0;
  }
  if(d && !strcmp(d->name,"timer")){
    u8 unit=rd8(p+IO_INFO+2); u32 sb=rd32(p+IO_INFO+16), sl=rd32(p+IO_INFO+20); u64 us;
    if(cmd==3 || cmd==4){
      if(sb && sl>=8){ u32 sec=rd32(sb), usec=rd32(sb+4); us=(u64)sec*1000000u+usec; }
      else { u32 off=rd32(p+IO_INFO+12); us=(unit==0)? (u64)off*16667u : off; }
      if(cmd==4){ u64 n=now_us(); us = us>n? us-n : 0; if(unit==0 && !sb) us=(u64)rd32(p+IO_INFO+12)*16667u; }
      wr32(p+84,0); io_later(ior,us); return 0;
    }
  }
  fprintf(stderr,"[dev] UNIMPLEMENTED device %s cmd %d (opt=%x off=%d send=%x/%d recv=%x/%d)\n",dn,cmd,rd32(p+IO_INFO+4),(int)rd32(p+IO_INFO+12),rd32(p+IO_INFO+16),rd32(p+IO_INFO+20),rd32(p+IO_INFO+24),rd32(p+IO_INFO+28));
  exit(7);
  return 0;
}
void hle_dev_init(void){
  hle_register(ftab,2);
  dev_item("timer"); dev_item("SPORT"); dev_item("cd-rom"); dev_item("ram");
  folio_create(F_GRAPHICS,"graphics",160);
  folio_create(F_AUDIO,"audio",120);
  folio_create(F_MATH,"operamath",60);
  folio_create(F_FILE,"file",60);
}

/* ---- import: the user's disc -> game folder (game.img = the disc's Launchme program, relocated; sewershark.bin = the disc) ----
   exit codes: 0 ok, 2 file can't be read as a 3DO disc, 3 not Sewer Shark (Europe), 4 can't write the game folder */
static u32 import_crc32(const u8*p,size_t n){ u32 c=0xffffffffu; for(size_t i=0;i<n;i++){ c^=p[i]; for(int k=0;k<8;k++) c=(c>>1)^(0xedb88320u&(0u-(c&1))); } return ~c; }
static void cue_to_bin(const char*src,char*out,size_t cap){
  strncpy(out,src,cap-1); out[cap-1]=0; size_t L=strlen(src); if(L<4||strcasecmp(src+L-4,".cue")) return;
  FILE*f=fopen(src,"r"); if(!f) return; char line[700];
  while(fgets(line,sizeof line,f)){ char*q=strstr(line,"FILE"); if(!q) continue; char*a=strchr(q,'"'); char*b=a?strchr(a+1,'"'):0; if(!a||!b) continue; *b=0;
    char dir[700]; strncpy(dir,src,sizeof dir-1); dir[sizeof dir-1]=0; char*sl=strrchr(dir,'\\'); char*sl2=strrchr(dir,'/'); if(sl2>sl) sl=sl2;
    if(a[1] && (a[2]==':' || a[1]=='\\' || a[1]=='/')) snprintf(out,cap,"%s",a+1); else if(sl){ sl[1]=0; snprintf(out,cap,"%s%s",dir,a+1); } else snprintf(out,cap,"%s",a+1);
    break; }
  fclose(f);
}
int disc_import(const char*src,const char*dir){
  char bin[700]; cue_to_bin(src,bin,sizeof bin);
  fprintf(stderr,"[import] %s -> %s\n",bin,dir);
  if(!disc_open(bin)){ fprintf(stderr,"[import] not a readable 3DO disc image\n"); return 2; }
  DiscFile*df=disc_find("Launchme"); if(!df||df->len<0x80||df->len>0x200000){ fprintf(stderr,"[import] no Launchme on this disc\n"); fclose(g_bin); g_bin=0; return 3; }
  u8*d=malloc(df->len); size_t n=disc_read(df,0,d,df->len);
  #define BE(o) be32f(d+(o))
  int rc=3;
  if(n==df->len){
    u32 size=BE(0x14)+BE(0x18);
    if(size==IMG_SIZE && size<=n){
      u32 rco=4+8+(BE(4)&0xffffff)*4, lst=0;
      for(u32 o=rco;o<rco+0x100&&o+4<=n;o+=4){ u32 w=BE(o); if((w&0xfffff000u)==0xe28f2000u){ u32 r=((w>>8)&15)*2, im=w&0xff; if(r) im=(im>>r)|(im<<(32-r)); lst=o+8+im; break; } }
      u8*m=malloc(size); u8*done=calloc(1,size); memcpy(m,d,size);
      for(u32 o=lst; lst && o+4<=n; o+=4){ u32 x=BE(o); if(x==0xffffffffu) break; if(x+4<=size && !done[x]){ done[x]=1; u32 v=be32f(m+x)+IMG_LOAD; m[x]=v>>24; m[x+1]=v>>16; m[x+2]=v>>8; m[x+3]=v; } }
      u32 crc=import_crc32(m,size); fprintf(stderr,"[import] Launchme %u bytes, image crc %08x\n",(unsigned)df->len,crc);
      if(crc==0xcd9f7185u){
        char p[800]; snprintf(p,sizeof p,"%s\\game.img",dir); FILE*o=fopen(p,"wb");
        rc = (o && fwrite(m,1,size,o)==size)? 0 : 4; if(o) fclose(o);
      }
      free(m); free(done);
    }
  }
  #undef BE
  free(d); fclose(g_bin); g_bin=0; g_nfiles=0;
  if(rc){ fprintf(stderr,"[import] %s\n", rc==3? "this is not the Sewer Shark (Europe) disc" : "cannot write game.img"); return rc; }
  /* copy the disc next to the game, so the original image is never needed again */
  char dst[800]; snprintf(dst,sizeof dst,"%s\\sewershark.bin",dir);
  char fs[800],fd[800]; if(GetFullPathNameA(bin,800,fs,0) && GetFullPathNameA(dst,800,fd,0) && !strcasecmp(fs,fd)) return 0;
  if(!CopyFileA(bin,dst,FALSE)){ fprintf(stderr,"[import] cannot copy the disc image (error %lu)\n",GetLastError()); return 4; }
  fprintf(stderr,"[import] done\n");
  return 0;
}
