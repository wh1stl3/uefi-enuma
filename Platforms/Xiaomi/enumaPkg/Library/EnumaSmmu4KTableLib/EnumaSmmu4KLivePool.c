/* SPDX-License-Identifier: MIT */
#include "EnumaSmmu4KLivePool.h"

#include <Library/ArmLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/CacheMaintenanceLib.h>

STATIC int
AllocatePage (void *Cookie, uint64_t *Physical, volatile uint64_t **Mapping)
{
  ENUMA_SMMU_4K_LIVE_POOL *Pool = Cookie;
  CONST ArmSmmu4KTableMapping *Memory = &Pool->Memory->pools[0];
  volatile uint64_t *Page;

  if (Physical == NULL || Mapping == NULL || Pool->Used == Memory->pages) {
    return 1;
  }
  Page = (volatile uint64_t *)Memory->mapping + Pool->Used * 512;
  ZeroMem ((VOID *)Page, EFI_PAGE_SIZE);
  *Physical = Memory->physical + Pool->Used * EFI_PAGE_SIZE;
  *Mapping = Page;
  ++Pool->Used;
  return 0;
}

STATIC volatile uint64_t *
FindPage (void *Cookie, uint64_t Physical)
{
  ENUMA_SMMU_4K_LIVE_POOL *Pool = Cookie;
  CONST ArmSmmu4KTableMapping *Memory = &Pool->Memory->pools[0];

  if ((Physical & (EFI_PAGE_SIZE - 1)) != 0 ||
      Physical < Memory->physical ||
      (Physical - Memory->physical) / EFI_PAGE_SIZE >= Pool->Used) {
    return NULL;
  }
  return (volatile uint64_t *)Memory->mapping +
    (Physical - Memory->physical) / sizeof (uint64_t);
}

STATIC int
OverlapsPages (void *Cookie, uint64_t Physical, uint64_t Bytes)
{
  ENUMA_SMMU_4K_LIVE_POOL *Pool = Cookie;
  UINT64 Base = Pool->Memory->pools[0].physical;
  UINT64 Length = Pool->Used * EFI_PAGE_SIZE;

  /* Difference comparisons also work for an interval ending at 2^64. */
  if (Bytes == 0 || Length == 0) {
    return 0;
  }
  return Physical >= Base ? Physical - Base < Length : Base - Physical < Bytes;
}

STATIC int
PublishPage (void *Cookie, volatile uint64_t *Mapping, size_t Bytes)
{
  ENUMA_SMMU_4K_LIVE_POOL *Pool = Cookie;
  UINTN Base = (UINTN)Pool->Memory->pools[0].mapping;
  UINTN Address = (UINTN)Mapping;

  if (Bytes != EFI_PAGE_SIZE || (Address & (EFI_PAGE_SIZE - 1)) != 0 ||
      Address < Base || (Address - Base) / EFI_PAGE_SIZE >= Pool->Used) {
    return 1;
  }
  /* Address return is not EFI_STATUS. Clean the actual allocated CPU page
   * to PoC, then complete publication before Live stores a parent link.
   */
  WriteBackDataCacheRange ((VOID *)Mapping, Bytes);
  ArmDataSynchronizationBarrier ();
  return 0;
}

EFI_STATUS
EFIAPI
EnumaSmmu4KBindLivePool (
  IN CONST ArmSmmu4KTableMemory *Memory,
  IN CONST ArmSmmu4KTableIo *Io,
  OUT ENUMA_SMMU_4K_LIVE_POOL *Pool
  )
{
  ArmSmmu4KTableIo Bound;

  if (Pool == NULL) {
    return EFI_INVALID_PARAMETER;
  }
  *Pool = (ENUMA_SMMU_4K_LIVE_POOL) {0};
  if (Memory == NULL || Io == NULL || Memory->count != 1 ||
      ArmSmmu4KBindTableMemory (Memory, &Bound) != ArmSmmu4KSuccess ||
      Io->cookie != Bound.cookie || Io->read_descriptor != Bound.read_descriptor ||
      Memory->pools[0].physical == 0 ||
      Memory->pools[0].physical >= (1ULL << 36) ||
      Memory->pools[0].pages > ((1ULL << 36) - Memory->pools[0].physical) / EFI_PAGE_SIZE ||
      (UINTN)Memory->pools[0].mapping != Memory->pools[0].physical) {
    return EFI_INVALID_PARAMETER;
  }
  Pool->Memory = Memory;
  Pool->Pages = (ArmSmmu4KTablePages) {Pool, AllocatePage, FindPage, OverlapsPages};
  Pool->Visibility = (ArmSmmu4KLiveVisibility) {Pool, PublishPage};
  return EFI_SUCCESS;
}
