/* SPDX-License-Identifier: MIT */
#include "EnumaSmmu4KTableLib.h"

#include <PiDxe.h>
#include <Library/BaseMemoryLib.h>
#include <Library/CacheMaintenanceLib.h>
#include <Library/DxeServicesTableLib.h>
#include <Library/UefiBootServicesTableLib.h>

/* Check every descriptor covering the pool, not just its first address.
 * GCD SystemMemory plus current WB and no read/write protection is the
 * firmware's normal writable WB mapping contract, under the existing
 * pre-EBS identity map (MemoryInitPei.c, MemoryPeim).
 */
STATIC
EFI_STATUS
CheckTableMemory (
  IN EFI_PHYSICAL_ADDRESS Base,
  IN UINTN Bytes
  )
{
  EFI_PHYSICAL_ADDRESS Cursor = Base;
  UINT64 Remaining = Bytes;

  while (Remaining != 0) {
    EFI_GCD_MEMORY_SPACE_DESCRIPTOR Descriptor;
    UINT64 Available;
    UINT64 CacheAttributes;
    EFI_STATUS Status;

    Status = gDS->GetMemorySpaceDescriptor (Cursor, &Descriptor);
    if (EFI_ERROR (Status)) {
      return Status;
    }

    if (Descriptor.BaseAddress > Cursor ||
        Descriptor.Length > MAX_UINT64 - Descriptor.BaseAddress ||
        Cursor - Descriptor.BaseAddress >= Descriptor.Length) {
      return EFI_UNSUPPORTED;
    }

    CacheAttributes = Descriptor.Attributes &
      (EFI_MEMORY_UC | EFI_MEMORY_WC | EFI_MEMORY_WT |
       EFI_MEMORY_WB | EFI_MEMORY_UCE);
    if (Descriptor.GcdMemoryType != EfiGcdMemoryTypeSystemMemory ||
        CacheAttributes != EFI_MEMORY_WB ||
        (Descriptor.Attributes & (EFI_MEMORY_WP | EFI_MEMORY_RP |
                                  EFI_MEMORY_RO)) != 0) {
      return EFI_UNSUPPORTED;
    }

    Available = Descriptor.Length - (Cursor - Descriptor.BaseAddress);
    if (Available > Remaining) {
      Available = Remaining;
    }
    Cursor += Available;
    Remaining -= Available;
  }
  return EFI_SUCCESS;
}

EFI_STATUS
EFIAPI
EnumaSmmu4KBindTablePool (
  IN UINTN Pages,
  IN UINTN PageBudget,
  OUT ArmSmmu4KTableMemory *Memory,
  OUT ArmSmmu4KTableIo *Io
  )
{
  EFI_PHYSICAL_ADDRESS Base = (1ULL << 36) - 1;
  UINTN Bytes;
  EFI_STATUS Status;
  EFI_STATUS CleanupStatus;

  if (Io != NULL) {
    *Io = (ArmSmmu4KTableIo) {0};
  }
  if (Memory != NULL) {
    *Memory = (ArmSmmu4KTableMemory) {0};
  }
  if (Io == NULL || Memory == NULL) {
    return EFI_INVALID_PARAMETER;
  }
  if (Pages == 0 || Pages > PageBudget || Pages > MAX_UINTN / EFI_PAGE_SIZE) {
    return EFI_INVALID_PARAMETER;
  }
  Bytes = Pages * EFI_PAGE_SIZE;
  if ((UINT64)Bytes > (1ULL << 36)) {
    return EFI_INVALID_PARAMETER;
  }

  Status = gBS->AllocatePages (AllocateMaxAddress, EfiBootServicesData, Pages, &Base);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  /* Save the handle before any fallible validation; failed FreePages must
   * never lose the allocation, even if the firmware returned an invalid PA.
   */
  Memory->count = 1;
  Memory->pools[0].physical = Base;
  Memory->pools[0].pages = Pages;
  Memory->pools[0].mapping = (CONST volatile uint64_t *)(UINTN)Base;
  if (Base == 0 || (Base & (EFI_PAGE_SIZE - 1)) != 0 ||
      Base >= (1ULL << 36) || (UINT64)Bytes > (1ULL << 36) - Base ||
      Base > MAX_UINTN || Bytes > MAX_UINTN - (UINTN)Base) {
    Status = EFI_UNSUPPORTED;
    goto Cleanup;
  }

  Status = CheckTableMemory (Base, Bytes);
  if (EFI_ERROR (Status)) {
    goto Cleanup;
  }

  ZeroMem ((VOID *)(UINTN)Base, Bytes);
  /* Real ArmCacheMaintenanceLib cleans to PoC and completes with DSB SY.
   * The return value is an address, not an EFI_STATUS.
   */
  WriteBackDataCacheRange ((VOID *)(UINTN)Base, Bytes);
  if (ArmSmmu4KBindTableMemory (Memory, Io) == ArmSmmu4KSuccess) {
    return EFI_SUCCESS;
  }
  Status = EFI_UNSUPPORTED;

Cleanup:
  *Io = (ArmSmmu4KTableIo) {0};
  CleanupStatus = gBS->FreePages (Base, Pages);
  if (EFI_ERROR (CleanupStatus)) {
    return CleanupStatus;
  }
  *Memory = (ArmSmmu4KTableMemory) {0};
  return Status;
}
