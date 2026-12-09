#pragma once
#include "rt.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- guest memory map (64 MB) ---- */
#define KB_ADDR      0x00102000u   /* KernelBase struct; vectors grow downward from here */
#define FOLIO_AREA   0x00104000u   /* other folios, 0x1000 each */
#define TASK_AREA    0x00110000u   /* task structs */
#define HEAP_BASE    0x00800000u
#define HEAP_END     0x03A00000u
#define STACK_TOP    0x03F00000u
#define STACK_SIZE   0x00040000u

/* argument helpers: r0-r3 then stack */
#define ARG(c,i) ((i)<4 ? (c)->r[i] : rd32((c)->r[13]+4*((i)-4)))
#define RET(c,v) ((c)->r[0]=(u32)(v))

typedef void (*HleFn)(Cpu*c);
typedef struct { const char* name; HleFn fn; } HleEnt;

/* guest helpers */
u32  g_alloc(u32 size, u32 align);      /* raw heap allocation (never freed) */
u32  gm_alloc(u32 size, u32 type);      /* AllocMem semantic (zeroed if FILL) */
void gm_free(u32 p);
char* gstr(u32 a);                      /* guest string -> host (static buffer) */
void gput_str(u32 a, const char* s);

/* items */
typedef struct { int used; int type; u32 ptr; int owner; int open; char name[40]; void* obj; u32 aux; } ItemEnt;
extern ItemEnt g_items[4096];
int  item_new(int type, u32 ptr, const char* name);
u32  item_ptr(int item);

/* folios: id numbers for vector encoding */
enum { F_KERNEL=0, F_GRAPHICS, F_AUDIO, F_MATH, F_FILE, F_MAXF };
#define HLE_ID(f,k) (((f)<<12)|(k))
extern const char* g_folio_names[];
const char* hle_name(int folio,int k);
u32  folio_create(int fid, const char* name, int nvec);

/* ARM call helper: call guest function pointer from HLE code (for callbacks) */
void guest_call(Cpu* c, u32 fn, u32 a0, u32 a1, u32 a2, u32 a3);
HleFn hle_find(const char* name);
