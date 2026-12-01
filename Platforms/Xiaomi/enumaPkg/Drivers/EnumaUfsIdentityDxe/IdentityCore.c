/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include "IdentityCore.h"
#include <string.h>
#include <limits.h>
_Static_assert(sizeof(void *) == 8, "Requires UEFI 64-bit field layouts");

const char *EiStatusName(EI_STATUS status) {
  static const char *names[] = {"ok","unread","null","range","read_failed","revision",
    "path","unsupported","pointer_changed","truncated","describe_failed",
    "handle_limit","allocation_failed","map_failed","already_run"};
  return status <= EI_ALREADY_RUN ? names[status] : "unknown";
}
static int FirmwareRam(uint32_t type) {
  return type == EfiLoaderCode || type == EfiLoaderData ||
    type == EfiBootServicesCode || type == EfiBootServicesData ||
    type == EfiRuntimeServicesCode || type == EfiRuntimeServicesData;
}
static int InRam(const EI_WORKSPACE *w, uint64_t at, size_t bytes) {
  uint64_t end, cursor;
  if (!at || !bytes || bytes > UINT64_MAX - at) return 0;
  end = at + bytes; cursor = at;
  while (cursor < end) {
    uint32_t i, matches = 0; uint64_t next = 0;
    for (i = 0; i < w->region_count; ++i) {
      const EI_REGION *r = &w->regions[i]; uint64_t limit;
      if (!r->length || r->length > UINT64_MAX - r->base) return 0;
      limit = r->base + r->length;
      if (r->base <= cursor && cursor < limit) {
        if (!FirmwareRam(r->type)) return 0;
        matches++; next = limit;
      }
      /* Also reject a second descriptor entering anywhere in the requested range. */
      if (cursor < r->base && r->base < end && r->base < next) return 0;
    }
    if (matches != 1) return 0;
    if (next > end) next = end;
    /* Detect overlaps regardless of descriptor enumeration order. */
    for (i = 0; i < w->region_count; ++i)
      if (cursor < w->regions[i].base && w->regions[i].base < next) return 0;
    cursor = next;
  }
  return 1;
}
static EI_STATUS Read(const EI_OPS *ops, const EI_WORKSPACE *w, uint64_t base,
                      size_t offset, size_t bytes, void *out) {
  uint64_t at;
  if (!base) return EI_NULL;
  if (offset > UINT64_MAX - base) return EI_RANGE;
  at = base + offset;
  if (!InRam(w, at, bytes)) return EI_RANGE;
  return ops->read(ops->context, at, bytes, out) ? EI_OK : EI_READ;
}
static EI_STATUS Media(const EI_OPS *ops, const EI_WORKSPACE *w, uint64_t at,
                       uint64_t revision, EFI_BLOCK_IO_MEDIA *m) {
  EI_STATUS s;
  memset(m, 0, sizeof(*m));
#define FIELD(f) do { s = Read(ops,w,at,offsetof(EFI_BLOCK_IO_MEDIA,f),sizeof(m->f),&m->f); if (s) return s; } while (0)
  FIELD(MediaId); FIELD(RemovableMedia); FIELD(MediaPresent); FIELD(LogicalPartition);
  FIELD(ReadOnly); FIELD(WriteCaching); FIELD(BlockSize); FIELD(IoAlign); FIELD(LastBlock);
  if (revision >= EFI_BLOCK_IO_PROTOCOL_REVISION2) {
    FIELD(LowestAlignedLba); FIELD(LogicalBlocksPerPhysicalBlock);
  }
  if (revision >= EFI_BLOCK_IO_PROTOCOL_REVISION3) FIELD(OptimalTransferLengthGranularity);
#undef FIELD
  if (m->MediaPresent > 1 || m->LogicalPartition > 1 || m->RemovableMedia > 1 ||
      m->ReadOnly > 1 || m->WriteCaching > 1 || !m->BlockSize ||
      (m->IoAlign > 1 && (m->IoAlign & (m->IoAlign - 1)))) return EI_READ;
  return EI_OK;
}
static EI_STATUS Path(const EI_OPS *ops, EI_WORKSPACE *w, uint64_t at, EI_RECORD *r) {
  uint32_t cursor = 0, nodes;
  for (nodes = 0; nodes < 128; ++nodes) {
    uint8_t h[4]; uint16_t length; EI_STATUS s;
    s = Read(ops,w,at,cursor,4,h); if (s) return s;
    length = (uint16_t)(h[2] | ((uint16_t)h[3] << 8));
    if (length < 4) return EI_PATH;
    if (length > EI_PATH_BYTES - cursor) return EI_TRUNCATED;
    s = Read(ops,w,at,cursor,length,r->path + cursor); if (s) return s;
    if (memcmp(h,r->path + cursor,4)) return EI_CHANGED;
    cursor += length;
    if (h[0] == 0x7f) {
      if (h[1] != 0xff || length != 4) return EI_UNSUPPORTED;
      r->path_length = cursor; return EI_OK;
    }
    if (h[0] == 3) {
      if (!((h[1] == 0x19 && length == 6) || (h[1] == 2 && length == 8))) return EI_UNSUPPORTED;
    } else if (h[0] == 4) {
      if (h[1] != 1 || length != 42) return EI_UNSUPPORTED;
    } else if (h[0] != 1 && h[0] != 2) return EI_UNSUPPORTED;
    if (cursor > EI_PATH_BYTES - 4) return EI_TRUNCATED;
  }
  return EI_TRUNCATED;
}
static EI_STATUS CaptureRecord(const EI_OPS *ops, EI_WORKSPACE *w, uint32_t i) {
  EI_DESCRIPTION before, after; uint64_t media, media_after, revision_after;
  EFI_BLOCK_IO_MEDIA check; EI_RECORD *r = &w->records[i]; EI_STATUS s;
  if (!ops->describe(ops->context,i,&before)) return EI_DESCRIBE;
  s = Read(ops,w,before.block_io,offsetof(EFI_BLOCK_IO_PROTOCOL,Revision),8,&r->revision); if (s) return s;
  if (r->revision != EFI_BLOCK_IO_PROTOCOL_REVISION && r->revision != EFI_BLOCK_IO_PROTOCOL_REVISION2 &&
      r->revision != EFI_BLOCK_IO_PROTOCOL_REVISION3) return EI_REVISION;
  s = Read(ops,w,before.block_io,offsetof(EFI_BLOCK_IO_PROTOCOL,Media),8,&media); if (s) return s;
  s = Media(ops,w,media,r->revision,&r->media); if (s) return s;
  s = Path(ops,w,before.device_path,r); if (s) return s;
  if (!ops->describe(ops->context,i,&after)) return EI_DESCRIBE;
  if (before.block_io != after.block_io || before.device_path != after.device_path) return EI_CHANGED;
  s = Read(ops,w,before.block_io,offsetof(EFI_BLOCK_IO_PROTOCOL,Revision),8,&revision_after); if (s) return s;
  s = Read(ops,w,before.block_io,offsetof(EFI_BLOCK_IO_PROTOCOL,Media),8,&media_after); if (s) return s;
  if (media != media_after || revision_after != r->revision) return EI_CHANGED;
  s = Media(ops,w,media_after,revision_after,&check); if (s) return s;
  if (memcmp(&check,&r->media,sizeof(check))) return EI_CHANGED;
  /* Revalidate every copied path byte without allocating another 16KiB buffer. */
  { uint32_t n; uint8_t bytes[64];
    for (n = 0; n < r->path_length; n += sizeof(bytes)) {
      size_t size = r->path_length - n; if (size > sizeof(bytes)) size = sizeof(bytes);
      s = Read(ops,w,before.device_path,n,size,bytes); if (s) return s;
      if (memcmp(bytes,r->path+n,size)) return EI_CHANGED;
    }
  }
  return EI_OK;
}
EI_STATUS EiCapture(EI_RUN_STATE *state, const EI_OPS *ops, const char *candidate, EI_WORKSPACE **out) {
  EI_WORKSPACE *w; uint32_t i; size_t size;
  if (!out || !state || !ops || !candidate || !ops->allocate || !ops->count ||
      !ops->map || !ops->describe || !ops->read) return EI_DESCRIBE;
  *out = NULL;
  if (state->attempted) return EI_ALREADY_RUN;
  state->attempted = 1;
  for (size = 0; size <= 64 && candidate[size]; ++size) { }
  if (!size || size > 64) return EI_DESCRIBE;
  w = ops->allocate(ops->context,sizeof(*w)); if (!w) return EI_ALLOC;
  memset(w,0,sizeof(*w)); *out = w;
  memcpy(w->candidate_id,candidate,size);
  if (!ops->count(ops->context,&w->reported_handles)) { w->reason = EI_DESCRIBE; return w->reason; }
  w->record_count = w->reported_handles < EI_HANDLES ? w->reported_handles : EI_HANDLES;
  for (i = 0; i < w->record_count; ++i) w->records[i].status = EI_UNREAD;
  /* Fixed workspace/handle buffers exist before the ordinary map snapshot. */
  if (!ops->map(ops->context,w->regions,EI_MAP_REGIONS,&w->region_count) ||
      !w->region_count || w->region_count > EI_MAP_REGIONS) { w->reason = EI_MAP; return w->reason; }
  if (w->reported_handles > EI_HANDLES) { w->truncated = 1; w->reason = EI_HANDLE_LIMIT; return w->reason; }
  w->capture_complete = 1;
  for (i = 0; i < w->record_count; ++i) {
    w->records[i].status = CaptureRecord(ops,w,i);
    w->records[i].truncated = w->records[i].status == EI_TRUNCATED;
    if (w->records[i].status) {
      w->capture_complete = 0;
      if (!w->reason) w->reason = w->records[i].status;
      if (w->records[i].truncated) w->truncated = 1;
    }
  }
  return w->reason;
}
