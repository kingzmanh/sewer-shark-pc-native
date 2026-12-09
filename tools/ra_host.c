/* Hidden libretro host: loads a core DLL, runs a game with no window/sound, dumps frames (BMP) and audio (WAV).
   usage: ra_host core.dll system_dir game.cue outdir frames [dump_every] [press_script]
   press_script: "frame:button,frame:button" joypad buttons (retro ids: 0=B 1=Y 2=SELECT 3=START 4=UP 5=DOWN 6=LEFT 7=RIGHT 8=A 9=X 10=L 11=R) held 4 frames */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdarg.h>

typedef struct { const char* path; const void* data; size_t size; const char* meta; } GameInfo;
typedef struct { unsigned base_w, base_h, max_w, max_h; float aspect; } Geo;
typedef struct { double fps, sample_rate; } Tim;
typedef struct { Geo geo; Tim timing; } AvInfo;
typedef struct { const char *library_name, *library_version, *valid_extensions; int need_fullpath, block_extract; } SysInfo;
typedef struct { const char* key; const char* value; } Var;

static char g_sys[600], g_out[600]; static int g_fmt = 0;
static FILE* g_wav; static uint32_t g_wavbytes; static int g_frame, g_every = 15; static double g_rate = 44100;
static int g_press[64][2], g_npress;

static void log_cb(int lvl, const char* fmt, ...) { va_list a; va_start(a, fmt); fprintf(stderr, "[core %d] ", lvl); vfprintf(stderr, fmt, a); va_end(a); }
struct LogI { void (*log)(int, const char*, ...); };
static struct LogI g_logi = { log_cb };
typedef struct { const char* key; const char* val; } KV;
static int env_cb(unsigned cmd, void* data) {
  switch (cmd & 0xFFFF) {
    case 9: *(const char**)data = g_sys; return 1;      /* SYSTEM_DIRECTORY */
    case 31: *(const char**)data = g_out; return 1;     /* SAVE_DIRECTORY */
    case 10: g_fmt = *(int*)data; return 1;             /* PIXEL_FORMAT */
    case 15: { Var* v = (Var*)data; v->value = 0; return 0; }  /* GET_VARIABLE -> defaults */
    case 17: *(unsigned char*)data = 0; return 1;       /* VARIABLE_UPDATE */
    case 27: *(struct LogI*)data = g_logi; return 1;    /* LOG_INTERFACE */
    case 18: return 1;                                  /* SUPPORT_NO_GAME */
    case 16: case 11: case 52: return 0;
    default: return 0;
  }
}
static void wr_wav_header(void) {
  if (!g_wav) return; uint8_t hd[44]; memset(hd, 0, 44); uint32_t sz = g_wavbytes + 36, fl = 16, sr = (uint32_t)g_rate, br = sr * 4; uint16_t fm = 1, ch = 2, ba = 4, bp = 16;
  memcpy(hd, "RIFF", 4); memcpy(hd + 4, &sz, 4); memcpy(hd + 8, "WAVEfmt ", 8); memcpy(hd + 16, &fl, 4); memcpy(hd + 20, &fm, 2); memcpy(hd + 22, &ch, 2);
  memcpy(hd + 24, &sr, 4); memcpy(hd + 28, &br, 4); memcpy(hd + 32, &ba, 2); memcpy(hd + 34, &bp, 2); memcpy(hd + 36, "data", 4); memcpy(hd + 40, &g_wavbytes, 4);
  long p = ftell(g_wav); fseek(g_wav, 0, SEEK_SET); fwrite(hd, 1, 44, g_wav); fseek(g_wav, p, SEEK_SET);
}
static void video_cb(const void* d, unsigned w, unsigned h, size_t pitch) {
  if (!d) return;
  if (g_frame % g_every) return;
  char fn[700]; snprintf(fn, sizeof fn, "%s\\emu%05d.bmp", g_out, g_frame);
  FILE* f = fopen(fn, "wb"); if (!f) return;
  uint32_t sz = 54 + w * h * 4, off = 54, bs = 40; int nh = -(int)h; uint8_t hd[54] = { 'B', 'M' };
  memcpy(hd + 2, &sz, 4); memcpy(hd + 10, &off, 4); memcpy(hd + 14, &bs, 4); memcpy(hd + 18, &w, 4); memcpy(hd + 22, &nh, 4); hd[26] = 1; hd[28] = 32;
  fwrite(hd, 1, 54, f);
  for (unsigned y = 0; y < h; y++) for (unsigned x = 0; x < w; x++) {
    uint32_t r, g, b;
    if (g_fmt == 1) { uint32_t p = ((const uint32_t*)((const uint8_t*)d + y * pitch))[x]; r = (p >> 16) & 255; g = (p >> 8) & 255; b = p & 255; }
    else if (g_fmt == 2) { uint16_t p = ((const uint16_t*)((const uint8_t*)d + y * pitch))[x]; r = ((p >> 11) & 31) << 3; g = ((p >> 5) & 63) << 2; b = (p & 31) << 3; }
    else { uint16_t p = ((const uint16_t*)((const uint8_t*)d + y * pitch))[x]; r = ((p >> 10) & 31) << 3; g = ((p >> 5) & 31) << 3; b = (p & 31) << 3; }
    uint32_t o = (r << 16) | (g << 8) | b; fwrite(&o, 4, 1, f);
  }
  fclose(f);
}
static void audio_cb(int16_t l, int16_t r) { (void)l; (void)r; }
static size_t audio_batch(const int16_t* d, size_t n) { if (g_wav) { fwrite(d, 4, n, g_wav); g_wavbytes += (uint32_t)n * 4; } return n; }
static void poll_cb(void) {}
static int16_t input_cb(unsigned port, unsigned dev, unsigned idx, unsigned id) {
  (void)idx; if (port != 0 || dev != 1) return 0;
  for (int i = 0; i < g_npress; i++) if ((unsigned)g_press[i][1] == id && g_frame >= g_press[i][0] && g_frame < g_press[i][0] + 4) return 1;
  return 0;
}

int main(int argc, char** argv) {
  if (argc < 6) { fprintf(stderr, "usage\n"); return 1; }
  strcpy(g_sys, argv[2]); strcpy(g_out, argv[4]); int frames = atoi(argv[5]); if (argc > 6) g_every = atoi(argv[6]);
  if (argc > 7) { char* s = strdup(argv[7]); for (char* t = strtok(s, ","); t && g_npress < 64; t = strtok(0, ",")) { sscanf(t, "%d:%d", &g_press[g_npress][0], &g_press[g_npress][1]); g_npress++; } }
  CreateDirectoryA(g_out, 0);
  HMODULE h = LoadLibraryA(argv[1]); if (!h) { fprintf(stderr, "load core failed\n"); return 2; }
#define FN(n) void* n = (void*)GetProcAddress(h, #n); if (!n) { fprintf(stderr, "missing " #n "\n"); return 3; }
  FN(retro_set_environment) FN(retro_set_video_refresh) FN(retro_set_audio_sample) FN(retro_set_audio_sample_batch) FN(retro_set_input_poll) FN(retro_set_input_state)
  FN(retro_init) FN(retro_load_game) FN(retro_run) FN(retro_get_system_av_info) FN(retro_set_controller_port_device)
  ((void (*)(void*))retro_set_environment)(env_cb);
  ((void (*)(void*))retro_set_video_refresh)(video_cb); ((void (*)(void*))retro_set_audio_sample)(audio_cb); ((void (*)(void*))retro_set_audio_sample_batch)(audio_batch);
  ((void (*)(void*))retro_set_input_poll)(poll_cb); ((void (*)(void*))retro_set_input_state)(input_cb);
  ((void (*)(void))retro_init)();
  GameInfo gi = { argv[3], 0, 0, 0 };
  if (!((int (*)(GameInfo*))retro_load_game)(&gi)) { fprintf(stderr, "load game failed\n"); return 4; }
  AvInfo av; memset(&av, 0, sizeof av); ((void (*)(AvInfo*))retro_get_system_av_info)(&av);
  g_rate = av.timing.sample_rate; fprintf(stderr, "core %ux%u fps %.2f rate %.0f fmt %d\n", av.geo.base_w, av.geo.base_h, av.timing.fps, g_rate, g_fmt);
  ((void (*)(unsigned, unsigned))retro_set_controller_port_device)(0, 1);
  char wp[700]; snprintf(wp, sizeof wp, "%s\\emu.wav", g_out); g_wav = fopen(wp, "wb"); { uint8_t z[44] = { 0 }; fwrite(z, 1, 44, g_wav); }
  for (g_frame = 0; g_frame < frames; g_frame++) ((void (*)(void))retro_run)();
  wr_wav_header(); fclose(g_wav);
  fprintf(stderr, "done %d frames, %u audio bytes\n", frames, g_wavbytes);
  return 0;
}
