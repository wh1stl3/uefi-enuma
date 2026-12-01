/* SPDX-License-Identifier: MIT */
#ifndef ENUMA_SMMU_4K_TABLE_LIB_H
#define ENUMA_SMMU_4K_TABLE_LIB_H

#include <Uefi.h>
#include "ArmSmmu4KTableMemory.h"

/*
 * CPU-only, pre-ExitBootServices allocation/binding; no hardware publication.
 * Memory and Io are caller-owned, unoccupied, mutually disjoint outputs, also
 * disjoint from the allocation. Retain Memory at a stable address and retain
 * the owned pages for the entire Io lifetime; use under an exclusive lease.
 * MemoryInitPei's identity map must remain in force. This does not remap pages,
 * establish a post-EBS lifetime, or authorize device access.
 *
 * Success: Memory describes one owned contiguous pool. Failure: Io is invalid;
 * Memory is empty unless FreePages failed, in which case Memory retains the
 * complete allocation handle (physical, pages) for caller cleanup and the
 * returned status is the FreePages error. Never use that failed mapping.
 *
 * Dependency: UniXNU kits/ArmSmmu4K@693f5d9cae8a408dd18b39f3f9fdc4228c934241,
 * tree 83969cd874503e65997ff7639f7dcf3d0a92cd17, MIT.
 * UEFI/cache interfaces: mu_basecore@cfb93724a06ff86ff5ba971413368a7809ee42a5,
 * BSD-2-Clause-Patent. No DSC/FDF integration is supplied.
 */
EFI_STATUS
EFIAPI
EnumaSmmu4KBindTablePool (
  IN UINTN Pages,
  IN UINTN PageBudget,
  OUT ArmSmmu4KTableMemory *Memory,
  OUT ArmSmmu4KTableIo *Io
  );

#endif
