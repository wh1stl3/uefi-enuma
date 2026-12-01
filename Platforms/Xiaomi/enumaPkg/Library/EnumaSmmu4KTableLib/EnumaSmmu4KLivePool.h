/* SPDX-License-Identifier: MIT */
#ifndef ENUMA_SMMU_4K_LIVE_POOL_H
#define ENUMA_SMMU_4K_LIVE_POOL_H

#include "EnumaSmmu4KTableLib.h"
#include "ArmSmmu4KLive.h"

/* Caller-owned, stable metadata; private fields must not be changed after bind.
 * One instance/arena per successful EnumaSmmu4KBindTablePool allocation.
 * Memory/Io and this object are disjoint, remain at stable addresses and live
 * with the entire allocation under the same exclusive pre-EBS lease.
 * No copying/rebinding/resetting an occupied instance or freeing individual
 * pages: even a failed Live update can have published or linked new pages.
 * Retain all pages until the arena is abandoned while independently known
 * inactive; poison/uncertain hardware requires Live's independent shutdown.
 * Never use ANY of the reserved pool (including its unallocated suffix) as
 * data resources. overlaps/find report only the allocated prefix.
 */
typedef struct {
  CONST ArmSmmu4KTableMemory *Memory;
  UINTN Used;
  ArmSmmu4KTablePages Pages;
  ArmSmmu4KLiveVisibility Visibility;
} ENUMA_SMMU_4K_LIVE_POOL;

/* Bind only an existing successful, unused TablePool, with its original Io.
 * Pool is an unoccupied output, disjoint from inputs and page storage.
 * Allocates no physical memory and claims no hardware ownership.
 * Allocate the root through Pool->Pages.allocate BEFORE LivePrepare, and
 * explicitly publish it through Visibility before any future activation.
 * Bind/Prepare do not activate a bank. LiveUpdate's actual ownership,
 * quiescence and lifetime requirements are not supplied by this adapter.
 * The identity map/current WB contract of TablePool must remain unchanged;
 * no EBS transition, mapping/protocol/issuer, or concurrency support.
 *
 * Sources: UniXNU@693f5d9cae8a408dd18b39f3f9fdc4228c934241,
 * kits/ArmSmmu4K tree 83969cd874503e65997ff7639f7dcf3d0a92cd17 (MIT);
 * mu_basecore@cfb93724a06ff86ff5ba971413368a7809ee42a5
 * CacheMaintenanceLib/ArmLib (BSD-2-Clause-Patent).
 */
EFI_STATUS
EFIAPI
EnumaSmmu4KBindLivePool (
  IN CONST ArmSmmu4KTableMemory *Memory,
  IN CONST ArmSmmu4KTableIo *Io,
  OUT ENUMA_SMMU_4K_LIVE_POOL *Pool
  );

#endif
