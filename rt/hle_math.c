/* OperaMath folio: 16.16 fixed point helpers */
#include "sched.h"
extern void hle_register(const HleEnt*,int);
#define H(n) static void h_##n(Cpu*c)
#define A(i) ARG(c,i)
H(MulUF16){ RET(c,(u32)(((u64)A(0)*(u64)A(1))>>16)); }
H(MulSF16){ RET(c,(u32)(((s64)(s32)A(0)*(s64)(s32)A(1))>>16)); }
H(DivUF16){ u32 b=A(1); RET(c,b?(u32)(((u64)A(0)<<16)/b):0); }
H(DivSF16){ s32 b=(s32)A(1); RET(c,b?(u32)(((s64)(s32)A(0)<<16)/b):0); }
H(DivRemUF16){ u32 b=A(1); u64 n=(u64)A(0)<<16; RET(c,b?(u32)(n/b):0); c->r[1]=b?(u32)(n%b):0; }
H(DivRemSF16){ s32 b=(s32)A(1); s64 n=(s64)(s32)A(0)<<16; RET(c,b?(u32)(n/b):0); c->r[1]=b?(u32)(n%b):0; }
H(RecipUF16){ u32 a=A(0); RET(c,a?(u32)((1ULL<<32)/a):0); }
H(RecipSF16){ s32 a=(s32)A(0); RET(c,a?(u32)((1LL<<32)/a):0); }
H(MulScalarF16){ /* MulScalarF16(dest*, src*, scalar, n) */ u32 d=A(0),s=A(1); s32 k=(s32)A(2); u32 n=A(3);
  for(u32 i=0;i<n;i++) wr32(d+4*i,(u32)(((s64)(s32)rd32(s+4*i)*k)>>16)); RET(c,0); }
H(Dot3_F16){ u32 a=A(0),b=A(1); s64 sum=0; for(int i=0;i<3;i++) sum+=(s64)(s32)rd32(a+4*i)*(s32)rd32(b+4*i); RET(c,(u32)(sum>>16)); }
H(Dot4_F16){ u32 a=A(0),b=A(1); s64 sum=0; for(int i=0;i<4;i++) sum+=(s64)(s32)rd32(a+4*i)*(s32)rd32(b+4*i); RET(c,(u32)(sum>>16)); }
H(MulVec3Mat33_F16){ /* (dest,vec,mat) */ u32 d=A(0),v=A(1),m=A(2); s32 x=rd32(v),y=rd32(v+4),z=rd32(v+8);
  for(int j=0;j<3;j++){ s64 s=(s64)x*(s32)rd32(m+4*j)+(s64)y*(s32)rd32(m+12+4*j)+(s64)z*(s32)rd32(m+24+4*j); wr32(d+4*j,(u32)(s>>16)); } RET(c,0); }
static const HleEnt tab[]={
 {"MulUF16",h_MulUF16},{"MulSF16",h_MulSF16},{"DivUF16",h_DivUF16},{"DivSF16",h_DivSF16},{"DivRemUF16",h_DivRemUF16},{"DivRemSF16",h_DivRemSF16},
 {"RecipUF16",h_RecipUF16},{"RecipSF16",h_RecipSF16},{"MulScalarF16",h_MulScalarF16},{"gDot3_F16",h_Dot3_F16},{"gDot4_F16",h_Dot4_F16},{"gMulVec3Mat33_F16",h_MulVec3Mat33_F16},
};
void hle_math_init(void){ hle_register(tab,sizeof tab/sizeof tab[0]); }
