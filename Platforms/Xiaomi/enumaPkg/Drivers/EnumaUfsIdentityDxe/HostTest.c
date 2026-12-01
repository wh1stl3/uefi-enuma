/* SPDX-License-Identifier: BSD-2-Clause-Patent -- mocks only, never EFI execution. */
#include "IdentityCore.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef struct {
  EFI_BLOCK_IO_PROTOCOL protocol[2]; EFI_BLOCK_IO_MEDIA media[2];
  uint8_t paths[2][128]; size_t path_size[2]; unsigned calls[2], reads;
  int mode, allocated;
} MOCK;
enum { NORMAL, ALLOC_FAIL, TOO_MANY, MISSING, MMIO, OVERFLOW, CROSS_PAGE,
       SHORT_OBJECT, CHANGING, BAD_PATH, MULTI, UNSUPPORTED, BAD_REV };
static void *Allocate(void *c, size_t n) {
  MOCK *m=c; m->allocated=1; return m->mode==ALLOC_FAIL ? NULL : calloc(1,n);
}
static int Count(void *c, uint32_t *count) {
  MOCK *m=c; assert(m->allocated); *count=m->mode==TOO_MANY ? 65 : 2; return 1;
}
static int Map(void *c, EI_REGION *r, uint32_t cap, uint32_t *count) {
  MOCK *m=c; assert(m->allocated && cap>=2);
  r[0]=(EI_REGION){0x1000,0x10000,m->mode==MMIO ? EfiMemoryMappedIO : EfiBootServicesData}; *count=1;
  if (m->mode==CROSS_PAGE) { r[0].length=0x1000; r[1]=(EI_REGION){0x2000,0x1000,EfiMemoryMappedIO}; *count=2; }
  return 1;
}
static int Describe(void *c, uint32_t i, EI_DESCRIPTION *out) {
  MOCK *m=c;
  if (m->mode==MISSING && i==1) return 0;
  out->block_io=0x1000+i*0x4000; out->device_path=0x3000+i*0x4000;
  if (m->mode==OVERFLOW) out->block_io=UINT64_MAX-3;
  if (m->mode==CROSS_PAGE) out->block_io=0x1ffc;
  if (m->mode==CHANGING && m->calls[i]) out->device_path++;
  m->calls[i]++; return 1;
}
static int Read(void *c, uint64_t at, size_t n, void *out) {
  MOCK *m=c; unsigned i; m->reads++;
  for (i=0;i<2;++i) {
    uint64_t p=0x1000+i*0x4000, a=0x2000+i*0x4000, d=0x3000+i*0x4000;
    size_t media_size=m->mode==SHORT_OBJECT ? 31 : 32; /* Revision1 baseline only */
    if (at>=p && at-p<=sizeof(m->protocol[i]) && n<=sizeof(m->protocol[i])-(at-p)) { memcpy(out,(uint8_t*)&m->protocol[i]+(at-p),n); return 1; }
    if (at>=a && at-a<=media_size && n<=media_size-(at-a)) { memcpy(out,(uint8_t*)&m->media[i]+(at-a),n); return 1; }
    if (at>=d && at-d<=m->path_size[i] && n<=m->path_size[i]-(at-d)) { memcpy(out,m->paths[i]+(at-d),n); return 1; }
  }
  return 0;
}
static void Init(MOCK *m, int mode) {
  unsigned i; uint8_t parent[]={3,0x19,6,0,1,3,0x7f,0xff,4,0};
  memset(m,0,sizeof(*m)); m->mode=mode;
  for (i=0;i<2;++i) {
    m->protocol[i].Revision=EFI_BLOCK_IO_PROTOCOL_REVISION;
    m->protocol[i].Media=(EFI_BLOCK_IO_MEDIA*)(uintptr_t)(0x2000+i*0x4000);
    m->media[i].MediaId=9; m->media[i].MediaPresent=1;
    m->media[i].LogicalPartition=(BOOLEAN)i; m->media[i].BlockSize=4096;
    m->media[i].IoAlign=8; m->media[i].LastBlock=i ? 19 : 99;
    memcpy(m->paths[i],parent,sizeof(parent)); m->path_size[i]=sizeof(parent);
  }
  { uint8_t *p=m->paths[1]+6; uint64_t start=10,count=20; uint32_t number=7;
    p[0]=4; p[1]=1; p[2]=42; p[3]=0; memcpy(p+4,&number,4); memcpy(p+8,&start,8); memcpy(p+16,&count,8);
    for(i=0;i<16;++i) p[24+i]=(uint8_t)i;
    p[40]=2; p[41]=2; memcpy(p+42,parent+6,4); m->path_size[1]=52;
  }
  if (mode==BAD_PATH) m->paths[0][2]=3;
  if (mode==MULTI) m->paths[0][7]=1;
  if (mode==UNSUPPORTED) m->paths[0][1]=0x7e;
  if (mode==BAD_REV) m->protocol[0].Revision=0;
}
static void Dump(const char *file, const EI_WORKSPACE *w) {
  unsigned i,j; FILE *f=fopen(file,"wb"); assert(f);
  fprintf(f,"{\"schema_version\":2,\"provenance\":{\"kind\":\"synthetic\",\"source\":\"C injected mocks only\"},\"envelope\":{\"candidate_id\":\"synthetic-host\",\"capture_complete\":true,\"reported_handles\":2,\"handle_limit\":64,\"truncated\":false,\"incomplete_reason\":\"\"},\"records\":[");
  for(i=0;i<w->record_count;++i) {
    const EI_RECORD *r=&w->records[i]; const EFI_BLOCK_IO_MEDIA *m=&r->media;
    if(i) fputc(',',f);
    fprintf(f,"{\"id\":\"mock-%u\",\"status\":\"%s\",\"reason\":\"\",\"truncated\":false,\"block_io_revision\":%llu,\"media\":{\"MediaId\":%u,\"RemovableMedia\":false,\"MediaPresent\":true,\"LogicalPartition\":%s,\"ReadOnly\":false,\"WriteCaching\":false,\"BlockSize\":%u,\"IoAlign\":%u,\"LastBlock\":%llu},\"device_path_hex\":\"",i,EiStatusName(r->status),(unsigned long long)r->revision,m->MediaId,m->LogicalPartition?"true":"false",m->BlockSize,m->IoAlign,(unsigned long long)m->LastBlock);
    for(j=0;j<r->path_length;++j) fprintf(f,"%02x",r->path[j]);
    fprintf(f,"\"}");
  }
  fprintf(f,"]}\n"); assert(fclose(f)==0);
}
int main(int argc, char **argv) {
  int mode; unsigned tested=0;
  const EI_STATUS expected[]={EI_OK,EI_ALLOC,EI_HANDLE_LIMIT,EI_DESCRIBE,EI_RANGE,EI_RANGE,EI_RANGE,EI_READ,EI_CHANGED,EI_PATH,EI_UNSUPPORTED,EI_UNSUPPORTED,EI_REVISION};
  for(mode=NORMAL;mode<=BAD_REV;++mode) {
    MOCK m; EI_RUN_STATE state={0}; EI_WORKSPACE *w=NULL,*again=NULL;
    EI_OPS ops={&m,Allocate,Count,Map,Describe,Read}; EI_STATUS result;
    Init(&m,mode); result=EiCapture(&state,&ops,"synthetic-host",&w);
    assert(result==expected[mode]);
    if (mode==NORMAL) { assert(w && w->capture_complete); if(argc==2) Dump(argv[1],w); }
    else if(w) assert(!w->capture_complete);
    if(mode==MMIO || mode==OVERFLOW || mode==CROSS_PAGE) assert(m.reads==0);
    assert(EiCapture(&state,&ops,"synthetic-host",&again)==EI_ALREADY_RUN && again==NULL);
    free(w); tested++;
  }
  printf("self-checked C injected core: %u scenarios, one-shot/no retry, no EFI calls\n",tested);
  return 0;
}
