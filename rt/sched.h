#pragma once
#include "hle.h"
typedef struct Thr {
  Cpu cpu; int item; u32 task; int pri; u32 sigs, alloc, waitbits;
  int state;            /* 0 ready, 1 running, 2 blocked, 3 dead */
  void* ev; u32 entry; u32 stacklo; char name[40];
  int waitio;           /* ior item waited on, or 0 */
} Thr;
extern Thr* g_cur;
typedef void (*EvFn)(void*);
void   ev_add(u64 delay_us, EvFn fn, void* arg);
u64    now_us(void);
void   sched_init(void);
Thr*   thr_create(const char* name, int pri, u32 entry, u32 sp, u32 task_item_out[1], u32 stacklo);
void   sched(void);                 /* current thread gave up CPU (state already set) */
void   thr_yield(void);
void   thr_signal(Thr* t, u32 bits);
u32    thr_wait(u32 mask);          /* WaitSignal semantic */
void   thr_wake_io(int ior);
Thr*   thr_by_item(int item);
