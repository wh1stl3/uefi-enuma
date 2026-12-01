/* SPDX-License-Identifier: MIT */
#ifndef ENUMA_SMMU_4K_IOMMU_DXE_H
#define ENUMA_SMMU_4K_IOMMU_DXE_H
#include <PiDxe.h>
#include <Protocol/IoMmu.h>
#include "EnumaSmmu4KLivePool.h"

typedef struct ENUMA_IOMMU_TOKEN ENUMA_IOMMU_TOKEN;
typedef struct ENUMA_IOMMU_BUFFER ENUMA_IOMMU_BUFFER;

/*
 * Trusted integration boundary, NOT an issuer or boolean ownership proof.
 * The caller retains the single controller/bank/ASID/streams/power/fault and
 * global SMMU lease for the entire instance lifetime, including poison.
 * Enter validates that lease, exact controller route, global/fault policy,
 * coherent_walk and CPU identity/cache/shareability contract, drains previous
 * DMA and quiesces ALL masters. Failure must change nothing. Leave(TRUE) may
 * end update quiescence; Leave(FALSE) MUST keep masters quiesced. Neither
 * relinquishes the lifetime lease/resources or certifies post-EBS retention.
 * No implementation or installation of this boundary exists on target.
 */
typedef struct {
  VOID *Cookie;
  EFI_STATUS (EFIAPI *Enter)(VOID *Cookie, EFI_HANDLE Controller);
  VOID (EFIAPI *Leave)(VOID *Cookie, BOOLEAN Complete);
} ENUMA_IOMMU_LEASE;

/*
 * Caller-stable, zero/unoccupied instance, disjoint from inputs and tables.
 * BSP Boot Services calls only; no AP, post-EBS, copying, rebinding or teardown.
 * Busy rejects reentrant firmware callbacks, not an AP locking primitive.
 * Tokens describe reservations/resources; actual translation state is ONLY
 * official LiveState and the same LivePool graph, never a shadow page table.
 */
typedef struct {
  EDKII_IOMMU_PROTOCOL Protocol;
  UINT32 Signature;
  BOOLEAN Busy;
  BOOLEAN Poisoned;
  BOOLEAN Prepared;
  EFI_HANDLE Controller;
  ENUMA_IOMMU_LEASE Lease;
  CONST ArmSmmu4KIo *Io;
  ENUMA_SMMU_4K_LIVE_POOL *Pool;
  ArmSmmu4KLiveArena Arena;
  ArmSmmu4KLiveState Live;
  ArmSmmu4KContextConfig Context;
  unsigned Bank, PollBudget, DataShareability;
  ENUMA_IOMMU_TOKEN *Tokens;
  ENUMA_IOMMU_BUFFER *Buffers;
} ENUMA_SMMU_4K_IOMMU;

/*
 * CPU-only construction over the ORIGINAL unused TablePool/LivePool. Allocates
 * root through that pool, calls LivePrepare, explicitly publishes root.
 * Does NOT activate a bank, observe MMIO, install a protocol, or establish the
 * lease. Context is a single lower, nonswitched native4K region. Inputs specify
 * future owned context facts; their truth is the Enter implementation's duty.
 * No target caller supplies that implementation; normal entry always refuses.
 * Any failure after root allocation retains instance and whole pool.
 *
 * Supported data profile: owned identity CPU memory with homogeneous GCD
 * SystemMemory WB or WC (normal NC), explicit shareability from the lease.
 * Only whole 4K pages; unsupported subpage buffers refuse, never overgrant
 * neighboring caller memory. No bounce allocation/copy in this adapter.
 * The real NonCoherent consumer retains its existing copy/cache semantics.
 * WRITE-only access refuses; READ and RW are exact.
 *
 * UniXNU@693f5d9 / ArmSmmu4K tree83969cd8 (MIT);
 * mu_basecore@cfb93724 UEFI interfaces/libraries (BSD-2-Clause-Patent).
 */
EFI_STATUS EFIAPI
EnumaSmmu4KIoMmuPrepare (
  ENUMA_SMMU_4K_IOMMU *Instance, EFI_HANDLE Controller,
  ENUMA_SMMU_4K_LIVE_POOL *Pool, CONST ArmSmmu4KIo *Io,
  CONST ArmSmmu4KConfig *Config, UINT64 Iova, UINT64 Bytes,
  CONST ArmSmmu4KContextConfig *Context, unsigned Bank,
  unsigned PollBudget, unsigned DataShareability, CONST ENUMA_IOMMU_LEASE *Lease
  );
EFI_STATUS EFIAPI EnumaSmmu4KIoMmuMap (
  EDKII_IOMMU_PROTOCOL *, EDKII_IOMMU_OPERATION, VOID *, UINTN *,
  EFI_PHYSICAL_ADDRESS *, VOID **);
EFI_STATUS EFIAPI EnumaSmmu4KIoMmuEntry (EFI_HANDLE, EFI_SYSTEM_TABLE *);
#endif
