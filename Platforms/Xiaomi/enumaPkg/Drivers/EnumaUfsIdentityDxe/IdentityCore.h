/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Host-testable internal core, NOT a firmware/menu/protocol ABI or DXE entry.
 */
#ifndef ENUMA_IDENTITY_CORE_H
#define ENUMA_IDENTITY_CORE_H
#include <Uefi.h>
#include <stdint.h>
#include <stddef.h>
#include <Protocol/BlockIo.h>
#define EI_HANDLES 64
#define EI_PATH_BYTES 16384
#define EI_MAP_REGIONS 128
typedef enum { EI_OK, EI_UNREAD, EI_NULL, EI_RANGE, EI_READ, EI_REVISION,
               EI_PATH, EI_UNSUPPORTED, EI_CHANGED, EI_TRUNCATED,
               EI_DESCRIBE, EI_HANDLE_LIMIT, EI_ALLOC, EI_MAP, EI_ALREADY_RUN } EI_STATUS;
typedef struct { uint64_t base, length; uint32_t type; } EI_REGION;
typedef struct { uint64_t block_io, device_path; } EI_DESCRIPTION;
typedef struct {
  EI_STATUS status;
  unsigned truncated;
  uint64_t revision;
  EFI_BLOCK_IO_MEDIA media; /* zeroed local padding; never copies provider padding */
  uint32_t path_length;
  uint8_t path[EI_PATH_BYTES];
} EI_RECORD;
typedef struct {
  char candidate_id[65];
  uint32_t reported_handles, record_count, region_count;
  unsigned capture_complete, truncated;
  EI_STATUS reason;
  EI_REGION regions[EI_MAP_REGIONS];
  EI_RECORD records[EI_HANDLES];
} EI_WORKSPACE;
typedef struct { unsigned attempted; } EI_RUN_STATE;
typedef struct {
  void *context;
  void *(*allocate)(void *, size_t);
  int (*count)(void *, uint32_t *);
  int (*map)(void *, EI_REGION *, uint32_t, uint32_t *);
  int (*describe)(void *, uint32_t, EI_DESCRIPTION *);
  int (*read)(void *, uint64_t, size_t, void *);
} EI_OPS;
/* Caller owns/frees workspace. Map is ordinary, after allocation; no EBS MapKey.
 * Normal installed providers, no concurrent uninstall/unload, remain assumptions.
 * Range inclusion does not prove object size/lifetime. No TPL/interrupt changes.
 */
EI_STATUS EiCapture(EI_RUN_STATE *, const EI_OPS *, const char *, EI_WORKSPACE **);
const char *EiStatusName(EI_STATUS);
#endif
