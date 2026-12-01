/* SPDX-License-Identifier: MIT */
#include "EnumaSmmu4KIoMmuDxe.h"
#include <Library/BaseMemoryLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/DxeServicesTableLib.h>
#include <Library/UefiBootServicesTableLib.h>

#define INSTANCE_SIG SIGNATURE_32('E','4','I','O')
#define PAGE_MASK (EFI_PAGE_SIZE - 1)

struct ENUMA_IOMMU_TOKEN {
  ENUMA_IOMMU_TOKEN *Next;
  ArmSmmu4KRange Range;
  UINT64 Access;
  UINT64 Allowed;
};
struct ENUMA_IOMMU_BUFFER {
  ENUMA_IOMMU_BUFFER *Next;
  VOID *Host;
  UINTN Pages;
};

STATIC ENUMA_SMMU_4K_IOMMU *
Instance (EDKII_IOMMU_PROTOCOL *This)
{
  ENUMA_SMMU_4K_IOMMU *S;
  if (This == NULL) {
    return NULL;
  }
  S = BASE_CR (This, ENUMA_SMMU_4K_IOMMU, Protocol);
  return S->Signature == INSTANCE_SIG && S->Prepared ? S : NULL;
}

STATIC EFI_STATUS
Begin (ENUMA_SMMU_4K_IOMMU *S)
{
  if (S == NULL) {
    return EFI_INVALID_PARAMETER;
  }
  if (S->Busy) {
    return EFI_NOT_READY;
  }
  S->Busy = TRUE;
  if (S->Poisoned || S->Live.poisoned) {
    S->Busy = FALSE;
    return EFI_DEVICE_ERROR;
  }
  return EFI_SUCCESS;
}

STATIC ENUMA_IOMMU_TOKEN **
Find (ENUMA_SMMU_4K_IOMMU *S, VOID *Mapping)
{
  ENUMA_IOMMU_TOKEN **P = &S->Tokens;
  while (*P != NULL && *P != Mapping) {
    P = &(*P)->Next;
  }
  return P;
}

STATIC BOOLEAN
Overlap (UINT64 A, UINT64 N, UINT64 B, UINT64 M)
{
  return A >= B ? A - B < M : B - A < N;
}

STATIC EFI_STATUS
DataAttributes (UINT64 Address, UINT64 Bytes, unsigned *Writeback)
{
  UINT64 Left = Bytes;
  BOOLEAN First = TRUE;
  while (Left != 0) {
    EFI_GCD_MEMORY_SPACE_DESCRIPTOR D;
    EFI_STATUS Status = gDS->GetMemorySpaceDescriptor (Address, &D);
    UINT64 Cache, Step;
    unsigned Wb;
    if (EFI_ERROR (Status)) {
      return Status;
    }
    if (D.GcdMemoryType != EfiGcdMemoryTypeSystemMemory ||
        D.BaseAddress > Address || Address - D.BaseAddress >= D.Length ||
        D.Length > MAX_UINT64 - D.BaseAddress ||
        (D.Attributes & (EFI_MEMORY_RP | EFI_MEMORY_RO | EFI_MEMORY_WP)) != 0) {
      return EFI_UNSUPPORTED;
    }
    Cache = D.Attributes & (EFI_MEMORY_UC | EFI_MEMORY_WC | EFI_MEMORY_WT |
                            EFI_MEMORY_WB | EFI_MEMORY_UCE);
    if (Cache != EFI_MEMORY_WB && Cache != EFI_MEMORY_WC) {
      return EFI_UNSUPPORTED;
    }
    Wb = Cache == EFI_MEMORY_WB;
    if (!First && Wb != *Writeback) {
      return EFI_UNSUPPORTED;
    }
    *Writeback = Wb;
    First = FALSE;
    Step = D.Length - (Address - D.BaseAddress);
    if (Step > Left) {
      Step = Left;
    }
    Address += Step;
    Left -= Step;
  }
  return EFI_SUCCESS;
}

/* No firmware callback or hardware action before Busy has been taken.
 * Reservations are sorted by IOVA and include every not-yet-authorized token.
 * Map never calls Enter, Live, a visibility callback or MMIO. */
EFI_STATUS EFIAPI
EnumaSmmu4KIoMmuMap (
  EDKII_IOMMU_PROTOCOL *This, EDKII_IOMMU_OPERATION Operation,
  VOID *HostAddress, UINTN *NumberOfBytes,
  EFI_PHYSICAL_ADDRESS *DeviceAddress, VOID **Mapping)
{
  ENUMA_SMMU_4K_IOMMU *S = Instance (This);
  ENUMA_IOMMU_TOKEN *T, **P;
  EFI_STATUS Status;
  UINT64 Address = (UINTN)HostAddress, Size, Start, Available, Limit;
  unsigned Wb = 0, Op;
  if (NumberOfBytes == NULL || DeviceAddress == NULL || Mapping == NULL) {
    return EFI_INVALID_PARAMETER;
  }
  Size = *NumberOfBytes;
  *NumberOfBytes = 0;
  *DeviceAddress = 0;
  *Mapping = NULL;
  Status = Begin (S);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  Status = EFI_INVALID_PARAMETER;
  if ((UINTN)Operation >= EdkiiIoMmuOperationMaximum || HostAddress == NULL || Size == 0) {
    goto Exit;
  }
  Status = EFI_UNSUPPORTED;
  if (((Address | Size) & PAGE_MASK) != 0 ||
      Address >= (1ULL << S->Arena.config.output_bits) ||
      Size > (1ULL << S->Arena.config.output_bits) - Address) {
    goto Exit;
  }
  /* Never grant data access to any part of the reserved table allocation,
   * including its unused suffix, not only LivePool's allocated prefix. */
  if (Overlap (Address, Size, S->Pool->Memory->pools[0].physical,
               S->Pool->Memory->pools[0].pages * EFI_PAGE_SIZE)) {
    goto Exit;
  }
  Status = DataAttributes (Address, Size, &Wb);
  if (EFI_ERROR (Status)) {
    goto Exit;
  }
  Start = S->Arena.iova;
  Limit = Start + S->Arena.bytes;
  if (Operation < EdkiiIoMmuOperationBusMasterRead64 && Limit > (1ULL << 32)) {
    Limit = 1ULL << 32;
  }
  P = &S->Tokens;
  /* First fit, allowing a page-granular short mapping as the protocol permits.
   * CommonBuffer is not copied/rebased at SetAttribute: address is final here. */
  while (*P != NULL) {
    if ((*P)->Range.iova > Start) {
      break;
    }
    Start = (*P)->Range.iova + (*P)->Range.bytes;
    P = &(*P)->Next;
  }
  if (Start >= Limit) {
    Status = EFI_OUT_OF_RESOURCES;
    goto Exit;
  }
  Available = Limit - Start;
  if (*P != NULL && (*P)->Range.iova - Start < Available) {
    Available = (*P)->Range.iova - Start;
  }
  if (Size > Available) {
    Size = Available;
  }
  if (Size == 0) {
    Status = EFI_OUT_OF_RESOURCES;
    goto Exit;
  }
  T = AllocateZeroPool (sizeof (*T));
  if (T == NULL) {
    Status = EFI_OUT_OF_RESOURCES;
    goto Exit;
  }
  Op = Operation % EdkiiIoMmuOperationBusMasterRead64;
  T->Allowed = Op == EdkiiIoMmuOperationBusMasterRead ? 1 :
               Op == EdkiiIoMmuOperationBusMasterWrite ? 2 : 3;
  T->Range = (ArmSmmu4KRange) {Start, Address, Size, 0, Wb, S->DataShareability};
  T->Next = *P;
  *P = T;
  *DeviceAddress = Start;
  *NumberOfBytes = (UINTN)Size;
  *Mapping = T;
  Status = EFI_SUCCESS;
Exit:
  S->Busy = FALSE;
  return Status;
}

/* All actual graph checking, child allocation, publication, invalidation,
 * synchronization and poisoning is official Live over the SAME table pool.
 * Tokens merely enumerate its committed resource ranges in sorted order.
 * A failed poisoned update never commits token permissions or releases it. */
STATIC EFI_STATUS
Update (ENUMA_SMMU_4K_IOMMU *S, ENUMA_IOMMU_TOKEN *T, UINT64 Access, BOOLEAN Map)
{
  ArmSmmu4KRange *Before = NULL, Change = T->Range;
  ArmSmmu4KLiveResult Result;
  ENUMA_IOMMU_TOKEN *Walk;
  UINTN Count = 0, I = 0;
  ArmSmmu4KStatus LiveStatus;
  for (Walk = S->Tokens; Walk != NULL; Walk = Walk->Next) {
    if (Walk->Access != 0) {
      ++Count;
    }
  }
  if (Count != 0) {
    Before = AllocatePool (Count * sizeof (*Before));
    if (Before == NULL) {
      return EFI_OUT_OF_RESOURCES;
    }
    for (Walk = S->Tokens; Walk != NULL; Walk = Walk->Next) {
      if (Walk->Access != 0) {
        Before[I++] = Walk->Range;
      }
    }
  }
  Change.permissions = (unsigned)Access;
  LiveStatus = ArmSmmu4KLiveUpdate (&S->Arena, &S->Live, S->Io, S->Bank,
    &S->Context, &S->Pool->Visibility, Before, Count, &Change, Map,
    S->PollBudget, &Result);
  if (S->Live.poisoned) {
    S->Poisoned = TRUE;
  }
  if (Before != NULL) {
    FreePool (Before);
  }
  if (LiveStatus != ArmSmmu4KSuccess || !Result.complete ||
      Result.must_retain_resources || (!Map && !Result.translation_removed)) {
    if (LiveStatus == ArmSmmu4KCapacity && !S->Live.poisoned) {
      return EFI_OUT_OF_RESOURCES; /* No leaves changed; table pages stay owned. */
    }
    /* Even an unexpected incomplete success must not free possibly visible
     * backing. No automatic replay/reset/rollback of a failed transaction. */
    S->Poisoned = TRUE;
    return EFI_DEVICE_ERROR;
  }
  T->Access = Map ? Access : 0;
  T->Range.permissions = Map ? (unsigned)Access : 0;
  return EFI_SUCCESS;
}

STATIC EFI_STATUS EFIAPI
SetAttribute (EDKII_IOMMU_PROTOCOL *This, EFI_HANDLE DeviceHandle,
              VOID *Mapping, UINT64 Access)
{
  ENUMA_SMMU_4K_IOMMU *S = Instance (This);
  ENUMA_IOMMU_TOKEN *T;
  BOOLEAN Entered = FALSE;
  EFI_STATUS Status = Begin (S);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  Status = EFI_INVALID_PARAMETER;
  T = *Find (S, Mapping);
  if (DeviceHandle == NULL || DeviceHandle != S->Controller || T == NULL) {
    goto Exit;
  }
  /* Exact permission profile. These refusals precede ANY lease, Live/MMIO,
   * old translation removal, or token assignment, even for an active token. */
  if ((Access & ~3ULL) != 0) {
    goto Exit;
  }
  Status = EFI_UNSUPPORTED;
  if (Access == 2 || (Access & ~T->Allowed) != 0) {
    goto Exit;
  }
  Status = EFI_SUCCESS;
  if (Access == T->Access) {
    goto Exit; /* Includes ungranted zero: no zero-permission Live range. */
  }
  Status = S->Lease.Enter (S->Lease.Cookie, S->Controller);
  if (EFI_ERROR (Status)) {
    goto Exit;
  }
  Entered = TRUE;
  if (T->Access != 0) {
    Status = Update (S, T, T->Access, FALSE);
    if (EFI_ERROR (Status)) {
      goto Exit;
    }
  }
  if (Access != 0) {
    Status = Update (S, T, Access, TRUE);
  }
Exit:
  if (Entered) {
    S->Lease.Leave (S->Lease.Cookie, !EFI_ERROR (Status));
  }
  S->Busy = FALSE;
  return Status;
}

STATIC EFI_STATUS EFIAPI
Unmap (EDKII_IOMMU_PROTOCOL *This, VOID *Mapping)
{
  ENUMA_SMMU_4K_IOMMU *S = Instance (This);
  ENUMA_IOMMU_TOKEN **P, *T;
  BOOLEAN Entered = FALSE;
  EFI_STATUS Status = Begin (S);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  P = Find (S, Mapping);
  T = *P;
  Status = EFI_INVALID_PARAMETER;
  if (T == NULL) {
    goto Exit;
  }
  if (T->Access != 0) {
    Status = S->Lease.Enter (S->Lease.Cookie, S->Controller);
    if (EFI_ERROR (Status)) {
      goto Exit;
    }
    Entered = TRUE;
    Status = Update (S, T, T->Access, FALSE);
    if (EFI_ERROR (Status)) {
      goto Exit;
    }
  }
  /* Also valid directly after a refused initial grant. If Live poisoned,
   * Begin refuses before reaching this point even when Access is still zero. */
  *P = T->Next;
  FreePool (T);
  Status = EFI_SUCCESS;
Exit:
  if (Entered) {
    S->Lease.Leave (S->Lease.Cookie, !EFI_ERROR (Status));
  }
  S->Busy = FALSE;
  return Status;
}

STATIC EFI_STATUS EFIAPI
AllocateBuffer (EDKII_IOMMU_PROTOCOL *This, EFI_ALLOCATE_TYPE Type,
                EFI_MEMORY_TYPE MemoryType, UINTN Pages, VOID **Host, UINT64 Attributes)
{
  ENUMA_SMMU_4K_IOMMU *S = Instance (This);
  ENUMA_IOMMU_BUFFER *B;
  EFI_PHYSICAL_ADDRESS Physical;
  unsigned Wb = 0;
  EFI_STATUS Status = Begin (S);
  (VOID)Type; /* Standard protocol: ignored, including AllocateAddress. */
  if (EFI_ERROR (Status)) {
    return Status;
  }
  Status = EFI_INVALID_PARAMETER;
  if (Host == NULL || Pages == 0 || Pages > MAX_UINTN / EFI_PAGE_SIZE ||
      (MemoryType != EfiBootServicesData && MemoryType != EfiRuntimeServicesData)) {
    goto Exit;
  }
  Status = EFI_UNSUPPORTED;
  if ((Attributes & ~(EDKII_IOMMU_ATTRIBUTE_MEMORY_CACHED |
                     EDKII_IOMMU_ATTRIBUTE_DUAL_ADDRESS_CYCLE)) != 0) {
    goto Exit;
  }
  B = AllocateZeroPool (sizeof (*B));
  Status = EFI_OUT_OF_RESOURCES;
  if (B == NULL) {
    goto Exit;
  }
  Physical = Attributes & EDKII_IOMMU_ATTRIBUTE_DUAL_ADDRESS_CYCLE ?
    (1ULL << S->Arena.config.output_bits) - 1 : MAX_UINT32;
  Status = gBS->AllocatePages (AllocateMaxAddress, MemoryType, Pages, &Physical);
  if (EFI_ERROR (Status)) {
    FreePool (B);
    goto Exit;
  }
  B->Host = (VOID *)(UINTN)Physical;
  B->Pages = Pages;
  B->Next = S->Buffers;
  S->Buffers = B;
  *Host = B->Host;
  Status = DataAttributes (Physical, Pages * EFI_PAGE_SIZE, &Wb);
  if (!EFI_ERROR (Status) &&
      (Attributes & EDKII_IOMMU_ATTRIBUTE_MEMORY_CACHED) != 0 && !Wb) {
    Status = EFI_UNSUPPORTED;
  }
  if (EFI_ERROR (Status)) {
    EFI_STATUS Cleanup = gBS->FreePages (Physical, Pages);
    if (EFI_ERROR (Cleanup)) {
      /* No mapping exists, but never lose the owned allocation handle.
       * Retain B and *Host; explicit FreeBuffer may later free this allocation.
       * No page/table or DMA rollback is performed. */
      Status = Cleanup;
    } else {
      S->Buffers = B->Next;
      FreePool (B);
      *Host = NULL;
    }
  }
Exit:
  S->Busy = FALSE;
  return Status;
}

STATIC EFI_STATUS EFIAPI
FreeBuffer (EDKII_IOMMU_PROTOCOL *This, UINTN Pages, VOID *Host)
{
  ENUMA_SMMU_4K_IOMMU *S = Instance (This);
  ENUMA_IOMMU_BUFFER **P, *B;
  ENUMA_IOMMU_TOKEN *T;
  EFI_STATUS Status = Begin (S);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  P = &S->Buffers;
  while (*P != NULL && ((*P)->Host != Host || (*P)->Pages != Pages)) {
    P = &(*P)->Next;
  }
  B = *P;
  Status = EFI_INVALID_PARAMETER;
  if (B == NULL) {
    goto Exit;
  }
  Status = EFI_ACCESS_DENIED;
  for (T = S->Tokens; T != NULL; T = T->Next) {
    if (Overlap ((UINTN)Host, Pages * EFI_PAGE_SIZE, T->Range.physical, T->Range.bytes)) {
      goto Exit; /* Even a reservation pins its backing. */
    }
  }
  Status = gBS->FreePages ((UINTN)Host, Pages);
  if (!EFI_ERROR (Status)) {
    *P = B->Next;
    FreePool (B);
  }
Exit:
  S->Busy = FALSE;
  return Status;
}

EFI_STATUS EFIAPI
EnumaSmmu4KIoMmuPrepare (
  ENUMA_SMMU_4K_IOMMU *S, EFI_HANDLE Controller,
  ENUMA_SMMU_4K_LIVE_POOL *Pool, CONST ArmSmmu4KIo *Io,
  CONST ArmSmmu4KConfig *Config, UINT64 Iova, UINT64 Bytes,
  CONST ArmSmmu4KContextConfig *Context, unsigned Bank,
  unsigned PollBudget, unsigned DataShareability, CONST ENUMA_IOMMU_LEASE *Lease)
{
  volatile uint64_t *Root;
  uint64_t Physical;
  ArmSmmu4KContextImage Image;
  if (S == NULL || Controller == NULL || Pool == NULL || Io == NULL ||
      Config == NULL || Context == NULL || Lease == NULL ||
      Lease->Enter == NULL || Lease->Leave == NULL || Pool->Used != 0 ||
      Pool->Memory == NULL || Pool->Memory->count != 1 ||
      Config->input_bits < 32 || Config->input_bits > 48 ||
      Context->upper != NULL || Context->upper_tables != NULL ||
      Context->ttbr0_switched || PollBudget == 0 ||
      (DataShareability != 2 && DataShareability != 3) ||
      Iova == 0 || Bytes == 0 || ((Iova | Bytes) & PAGE_MASK) != 0 ||
      Iova >= (1ULL << Config->input_bits) ||
      Bytes > (1ULL << Config->input_bits) - Iova) {
    return EFI_INVALID_PARAMETER;
  }
  ZeroMem (S, sizeof (*S)); /* Unoccupied caller output, never a reset API. */
  S->Controller = Controller;
  S->Pool = Pool;
  S->Io = Io;
  S->Lease = *Lease;
  S->Bank = Bank;
  S->PollBudget = PollBudget;
  S->DataShareability = DataShareability;
  if (Pool->Pages.allocate (Pool->Pages.cookie, &Physical, &Root) != 0) {
    return EFI_OUT_OF_RESOURCES;
  }
  S->Arena = (ArmSmmu4KLiveArena) {*Config, Iova, Bytes, 0, &Pool->Pages, NULL, 0};
  S->Arena.config.table_physical = Physical;
  if (ArmSmmu4KLivePrepare (&S->Arena, &S->Live) != ArmSmmu4KSuccess) {
    return EFI_UNSUPPORTED;
  }
  S->Context = *Context;
  S->Context.lower = &S->Arena.config;
  S->Context.lower_tables = &S->Live.tables;
  if (ArmSmmu4KEncodeContext (&S->Context, &Image) != ArmSmmu4KSuccess) {
    return EFI_UNSUPPORTED;
  }
  if (Pool->Visibility.publish_table_page (Pool->Visibility.cookie, Root, EFI_PAGE_SIZE) != 0) {
    S->Poisoned = TRUE;
    return EFI_DEVICE_ERROR;
  }
  S->Protocol = (EDKII_IOMMU_PROTOCOL) {EDKII_IOMMU_PROTOCOL_REVISION,
    SetAttribute, EnumaSmmu4KIoMmuMap, Unmap, AllocateBuffer, FreeBuffer};
  S->Signature = INSTANCE_SIG;
  S->Prepared = TRUE;
  return EFI_SUCCESS;
}

/* No production lease/route/global/fault/coherency issuer exists.
 * Never install the otherwise real protocol from the normal DXE entry. */
EFI_STATUS EFIAPI
EnumaSmmu4KIoMmuEntry (EFI_HANDLE Image, EFI_SYSTEM_TABLE *SystemTable)
{
  (VOID)Image;
  (VOID)SystemTable;
  return EFI_ACCESS_DENIED;
}
