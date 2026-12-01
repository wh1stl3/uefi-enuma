/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Host adapter for unmodified public MsGraphicsPkg QrEncoderLib. No GOP/EFI calls.
 */
#include <Uefi.h>
#include <Library/QrEncoderLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/BaseMemoryLib.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>
static unsigned live;
VOID *EFIAPI AllocatePool(UINTN n) { void *p=malloc(n); if(p) live++; return p; }
VOID *EFIAPI AllocateZeroPool(UINTN n) { void *p=calloc(1,n); if(p) live++; return p; }
VOID *EFIAPI AllocateCopyPool(UINTN n, CONST VOID *s) { void *p=AllocatePool(n); if(p) memcpy(p,s,n); return p; }
VOID EFIAPI FreePool(VOID *p) { if(p) { assert(live); live--; free(p); } }
VOID *EFIAPI CopyMem(VOID *d, CONST VOID *s, UINTN n) { return memmove(d,s,n); }
VOID *EFIAPI SetMem32(VOID *p, UINTN n, UINT32 v) { UINTN i; for(i=0;i<n/4;i++) ((UINT32*)p)[i]=v; return p; }
static int Render(const unsigned char *data, size_t n, int side, int allocation_fail, int blt_fail, const char *file) {
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL *pixels=NULL; EFI_STATUS status; FILE *f; size_t i;
  /* Geometry/first-buffer failure guard is the caller contract, not proof that
     every internal QR-library OOM path is recoverable. */
  void *scratch;
  if(side<=0 || side>2048 || !n || n>1200) return 1;
  scratch=allocation_fail ? NULL : malloc(16);
  if(!scratch) return 1;
  status=QrEncodeData(QrAutoVersion,QrECLevel_M,QrByteMode,0,(UINT8*)data,(UINT16)n,side,&pixels);
  free(scratch);
  if(EFI_ERROR(status)) { if(pixels) FreePool(pixels); return 1; }
  if(blt_fail) { FreePool(pixels); assert(live==0); return 1; } /* injected Blt error; no actual GOP */
  if(!file) { FreePool(pixels); assert(live==0); return 0; }
  f=fopen(file,"wb"); assert(f); fprintf(f,"P6\n%d %d\n255\n",side,side);
  for(i=0;i<(size_t)side*(size_t)side;i++) { fputc(pixels[i].Red,f); fputc(pixels[i].Green,f); fputc(pixels[i].Blue,f); }
  assert(fclose(f)==0); FreePool(pixels); assert(live==0); return 0;
}
int main(int argc, char **argv) {
  unsigned char data[1201]; size_t n; FILE *f;
  if(argc==2 && !strcmp(argv[1],"--selftest")) {
    assert(Render((unsigned char*)"synthetic",9,0,0,0,NULL)==1);
    assert(Render((unsigned char*)"synthetic",9,2147483647,0,0,NULL)==1);
    assert(Render((unsigned char*)"synthetic",9,512,1,0,NULL)==1);
    assert(Render((unsigned char*)"synthetic",9,512,0,1,NULL)==1);
    assert(live==0); puts("self-checked QR host guard: zero/overflow/alloc/Blt error and cleanup"); return 0;
  }
  if(argc!=3) return 2;
  f=fopen(argv[1],"rb"); assert(f); n=fread(data,1,sizeof(data),f); fclose(f);
  if(n>1200) return 2;
  return Render(data,n,512,0,0,argv[2]);
}
