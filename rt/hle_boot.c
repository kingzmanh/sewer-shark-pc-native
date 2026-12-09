/* Boot configuration: game.img next to the exe, disc image path from sewershark.cfg or a file dialog */
#include <windows.h>
#include <commdlg.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

void boot_paths(int argc, char** argv, char* imgbuf, char* cfgdisc){
  char exedir[600] = ".";
  char ep[600];
  GetModuleFileNameA(0, ep, 600);
  char* sl = strrchr(ep, '\\');
  if (sl) { *sl = 0; strcpy(exedir, ep); }
  snprintf(imgbuf, 700, "%s\\game.img", exedir);
  cfgdisc[0] = 0;
  if (argc > 2 || getenv("SS_DISC")) return;
  /* the game folder the installer (or the first start) made: game.img + sewershark.bin */
  char bp[700];
  snprintf(bp, sizeof bp, "%s\\sewershark.bin", exedir);
  if (GetFileAttributesA(bp) != INVALID_FILE_ATTRIBUTES) strcpy(cfgdisc, bp);
  /* developer setup: sewershark.cfg names a disc image somewhere else */
  char cp[700];
  snprintf(cp, sizeof cp, "%s\\sewershark.cfg", exedir);
  FILE* cf = cfgdisc[0] ? 0 : fopen(cp, "r");
  if (cf) {
    if (fgets(cfgdisc, 700, cf)) {
      size_t L = strlen(cfgdisc);
      while (L && (cfgdisc[L - 1] == '\n' || cfgdisc[L - 1] == '\r')) cfgdisc[--L] = 0;
    }
    fclose(cf);
  }
  if (cfgdisc[0] && GetFileAttributesA(imgbuf) != INVALID_FILE_ATTRIBUTES) return;
  /* first start without the installer: ask for the user's disc and build the game folder from it */
  for (;;) {
    char pick[700] = "";
    OPENFILENAMEA ofn;
    memset(&ofn, 0, sizeof ofn);
    ofn.lStructSize = sizeof ofn;
    ofn.lpstrFilter = "Sewer Shark 3DO disc image (*.cue;*.bin;*.iso)\0*.cue;*.bin;*.iso\0All files\0*.*\0\0";
    ofn.lpstrFile = pick;
    ofn.nMaxFile = 700;
    ofn.lpstrTitle = "Sewer Shark: pick your own 3DO disc image (Europe)";
    ofn.Flags = OFN_FILEMUSTEXIST;
    if (!GetOpenFileNameA(&ofn)) exit(1);
    extern int disc_import(const char*, const char*);
    SetCursor(LoadCursor(0, IDC_WAIT));
    int rc = disc_import(pick, exedir);
    if (rc == 0) { strcpy(cfgdisc, bp); return; }
    MessageBoxA(0, rc == 2 ? "That file could not be read as a 3DO disc image." :
                   rc == 3 ? "That is not the Sewer Shark (Europe) 3DO disc." :
                             "The game folder could not be written (is the disk full?).",
                "Sewer Shark", MB_OK | MB_ICONERROR);
  }
}

/* SewerShark.exe --import <disc .cue/.bin/.iso> [game folder]: the installer's step */
int boot_import(int argc, char** argv){
  if (argc < 3 || strcmp(argv[1], "--import")) return -1;
  char dir[600] = ".";
  if (argc > 3) strcpy(dir, argv[3]);
  else { GetModuleFileNameA(0, dir, 600); char* sl = strrchr(dir, '\\'); if (sl) *sl = 0; }
  char lp[700]; snprintf(lp, sizeof lp, "%s\\sewershark.log", dir);
  freopen(lp, "w", stderr); setvbuf(stderr, 0, _IONBF, 0);
  extern int disc_import(const char*, const char*);
  return disc_import(argv[2], dir);
}

/* headless = test mode (no window, no sound): set by SS_HIDDEN / SS_DUMP / SS_WAV (all my test runs use one of these) */
int rt_headless(void){ return getenv("SS_HIDDEN") || getenv("SS_DUMP") || getenv("SS_WAV") || getenv("SS_HEADLESS"); }

/* visible runs: stderr -> sewershark.log next to the exe, and a crash reporter that names the guest thread + exception */
extern const char* sched_cur_name(void);
static LONG WINAPI crash_filter(EXCEPTION_POINTERS* ep){
  fprintf(stderr, "\n[CRASH] exception %08lx at host addr %p, guest thread '%s'\n", (unsigned long)ep->ExceptionRecord->ExceptionCode, ep->ExceptionRecord->ExceptionAddress, sched_cur_name());
  if (ep->ExceptionRecord->NumberParameters >= 2) fprintf(stderr, "[CRASH] access type %d addr %p\n", (int)ep->ExceptionRecord->ExceptionInformation[0], (void*)ep->ExceptionRecord->ExceptionInformation[1]);
  fflush(stderr);
  if (!rt_headless()) MessageBoxA(0, "Sewer Shark crashed. Details were written to sewershark.log next to the exe.", "Sewer Shark", MB_OK | MB_ICONERROR);
  return EXCEPTION_EXECUTE_HANDLER;
}
void boot_log(void){
  SetUnhandledExceptionFilter(crash_filter);
  if (rt_headless()) return;
  char ep[600]; GetModuleFileNameA(0, ep, 600);
  char* sl = strrchr(ep, '\\'); if (sl) *sl = 0;
  char lp[700]; snprintf(lp, sizeof lp, "%s\\sewershark.log", ep);
  freopen(lp, "w", stderr); setvbuf(stderr, 0, _IONBF, 0);
}

