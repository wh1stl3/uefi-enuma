/**
  Portion of this Code is Written by Referencing this:
  linux/drivers/iommu/arm/arm-smmu/arm-smmu.c

  Copyright (c) 2024-2025. Project Aloha Authors. All rights reserved.
  Copyright (c) 2022-2025. DuoWoA Authors.
  Copyright (c) 2023-2026. Project Silicium Authors.

  SPDX-License-Identifier: MIT
*/

#include <Library/ArmSmmuDetachLib.h>
#include <Library/MemoryMapHelperLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/TimerLib.h>

#include "SmmuV2.h"

//
// Global Variables
//
STATIC ARM_SMMU_V2_DEVICE SmmuDevice;

VOID
ArmSmmuDisableContextBank (IN UINT32 ContextBankIndex)
{
  UINT32 FaultStatus;

  // Clear Page Table Base Addresses
  ArmSmmuCbWrite64 (&SmmuDevice, ContextBankIndex, ARM_SMMU_CB_TTBR0, 0);
  ArmSmmuCbWrite64 (&SmmuDevice, ContextBankIndex, ARM_SMMU_CB_TTBR1, 0);

  // Clear CB_TCR
  ArmSmmuCbWrite (&SmmuDevice, ContextBankIndex, ARM_SMMU_CB_TCR, 0);

  // Get Fault Status
  FaultStatus = ArmSmmuCbRead (&SmmuDevice, ContextBankIndex, ARM_SMMU_CB_FSR);

  // Clear Fault Status
  if (FaultStatus) {
    ArmSmmuCbWrite (&SmmuDevice, ContextBankIndex, ARM_SMMU_CB_FSR, FaultStatus);
  }
}

VOID
ArmSmmuFreeContextBank (IN UINT32 ContextBankIndex)
{
  UINT32 Cbar;
  UINT32 CbarType;
  UINT32 CbarVmid;

  // Disable Context Bank
  ArmSmmuDisableContextBank (ContextBankIndex);

  // Get GR1_CBAR
  Cbar = ArmSmmuGr1Read (&SmmuDevice, ARM_SMMU_GR1_CBAR (ContextBankIndex));

  // Set CBAR_TYPE
  CbarType  = (Cbar >> CBAR_TYPE_SHIFT);
  CbarType &= CBAR_TYPE_MASK;

  // Set CBAR_VMID
  CbarVmid  = (Cbar >> CBAR_VMID_SHIFT);
  CbarVmid &= CBAR_VMID_MASK;

  // Verify CBAR_TYPE & CBAR_VMID
  if (CbarType != CBAR_TYPE_S2_TRANS && CbarType != CBAR_TYPE_S1_TRANS_S2_FAULT && (CbarType != CBAR_TYPE_S1_TRANS_S2_BYPASS || CbarVmid != 0xFF)) {
    // Set CBAR
    Cbar  = ((CBAR_TYPE_S1_TRANS_S2_BYPASS & CBAR_TYPE_MASK) << CBAR_TYPE_SHIFT);
    Cbar |= ((0xFF & CBAR_VMID_MASK) << CBAR_VMID_SHIFT);

    // Write GR1_CBAR
    ArmSmmuGr1Write (&SmmuDevice, ARM_SMMU_GR1_CBAR (ContextBankIndex), Cbar);
  }
}

BOOLEAN
ArmSmmuSkipStream (
  IN UINT32        StreamMask,
  IN UINT32        MaskedStreamId,
  IN CONST UINT16 *SkipStreams,
  IN UINT8         SkipStreamCount)
{
  // Verify Skip Strams
  if (SkipStreams == NULL) {
    return FALSE;
  }

  // Loop thru all Skip Strams
  for (UINTN i = 0; i < SkipStreamCount; i++) {
    // Verify Stream ID
    if ((SkipStreams[i] & ~StreamMask) == MaskedStreamId) {
      return TRUE;
    }
  }

  return FALSE;
}

VOID
ArmSmmuDetachAll (
  IN CONST UINT16 *SkipStreams,
  IN UINT8         SkipStreamCount)
{
  UINT32 ContextBank[16];
  UINT32 NumContextBanks = 0;

  // Get GR0_ID0
  UINT32 Id0 = ArmSmmuGr0Read (&SmmuDevice, ARM_SMMU_GR0_ID0);

  // Get the Number of SMRGs
  UINT32 NumSmrg = (Id0 >> 0) & 0xFF;

  // Go thru each SMRG
  for (UINT32 i = 0; i < NumSmrg; i++) {
    UINT32 ContextBankIndex;
    UINT32 MaskedSmrId;
    UINT32 SmrMask;
    UINT32 SmrId;
    UINT32 S2cr;
    UINT32 Smr;

    // Get GR0_SMR
    Smr = ArmSmmuGr0Read (&SmmuDevice, ARM_SMMU_GR0_SMR (i));

    // Verify SMR
    if (!(Smr & SMR_VALID)) {
      continue;
    }

    // Get GR0_S2CR
    S2cr = ArmSmmuGr0Read (&SmmuDevice, ARM_SMMU_GR0_S2CR (i));

    // Extract Context Bank index and type
    ContextBankIndex = (S2cr >> S2CR_CBNDX_SHIFT) & S2CR_CBNDX_MASK;

    // Extract Stream ID and Mask
    SmrId   = (Smr >> SMR_ID_SHIFT) & SMR_ID_MASK;
    SmrMask = (Smr >> SMR_MASK_SHIFT) & SMR_ID_MASK;

    // Set Masked SMR ID
    MaskedSmrId = SmrId & ~SmrMask;

    // Verify Stream
    if (ArmSmmuSkipStream (SmrMask, MaskedSmrId, SkipStreams, SkipStreamCount)) {
      BOOLEAN AlreadyTracked = FALSE;

      // Go thru each Contect Bank
      for (UINT32 i = 0; i < NumContextBanks; i++) {
        // Compare Context Bank Index
        if (ContextBank[i] == ContextBankIndex) {
          AlreadyTracked = TRUE;
          break;
        }
      }

      // ?
      if (!AlreadyTracked && NumContextBanks < 16) {
        ContextBank[NumContextBanks++] = ContextBankIndex;
      }

      // Skip this Context Bank
      continue;
    }

    // Set FAULT Mode
    S2cr  = ((S2CR_TYPE_FAULT & S2CR_TYPE_MASK) << S2CR_TYPE_SHIFT);
    S2cr |= ((ContextBankIndex & S2CR_CBNDX_MASK) << S2CR_CBNDX_SHIFT);

    // Write GR0_S2CR
    ArmSmmuGr0Write (&SmmuDevice, ARM_SMMU_GR0_S2CR (i), S2cr);

    // Invalidate SMR Entry
    Smr &= ~SMR_VALID;
  
    // Write GR0_SMR
    ArmSmmuGr0Write (&SmmuDevice, ARM_SMMU_GR0_SMR (i), Smr);
  }

  // Invalidate TLB
  ArmInvalidateTlb ();

  // Go thru all Context Banks
  for (UINT32 i = 0; i < SmmuDevice.NumContextBanks; i++) {
    BOOLEAN AlreadyTracked = FALSE;

    // Go thru each Context Bank
    for (UINT32 j = 0; j < NumContextBanks; j++) {
      // Compare Context Bank ID
      if (ContextBank[j] == i) {
        AlreadyTracked = TRUE;
        break;
      }
    }

    // Skip Context Bank
    if (AlreadyTracked) {
      continue;
    }

    // Free Context Bank
    ArmSmmuFreeContextBank (i);
  }

  // QCOM SM8250 forbids S2CR TYPE=BYPASS (1) -> converts to FAULT (2).
  // Route USB0 (SID 0x0000) via S2CR TYPE=TRANS (0) to an unused Context Bank with SCTLR.M=0 (1:1 pass-through).
  {
    BOOLEAN HasSid0 = FALSE;
    for (UINT32 i = 0; i < NumSmrg; i++) {
      UINT32 Smr = ArmSmmuGr0Read (&SmmuDevice, ARM_SMMU_GR0_SMR (i));
      if ((Smr & SMR_VALID) && (((Smr >> SMR_ID_SHIFT) & SMR_ID_MASK) == 0) &&
          (((Smr >> SMR_MASK_SHIFT) & SMR_ID_MASK) == 0)) {
        HasSid0 = TRUE;
        break;
      }
    }
    if (!HasSid0 && SmmuDevice.NumContextBanks > 5) {
      // SM8250 high CBs (e.g. CB73) are TZ-owned; prefer CB5 (SM8250-AC USB0 non-secure CB),
      // falling back to the first unused low non-secure CB in 4..15.
      UINT32 UsbCb = 5u;
      for (UINT32 cand = 5u; cand < 16u && cand < SmmuDevice.NumContextBanks; cand++) {
        BOOLEAN Used = FALSE;
        for (UINT32 j = 0; j < NumContextBanks; j++) {
          if (ContextBank[j] == cand) {
            Used = TRUE;
            break;
          }
        }
        if (!Used) {
          UsbCb = cand;
          break;
        }
      }
      ArmSmmuCbWrite (&SmmuDevice, UsbCb, 0x00u, 0xE0u); // SCTLR: M=0 (pass-through)
      for (INT32 i = (INT32)NumSmrg - 1; i >= 0; i--) {
        if (!(ArmSmmuGr0Read (&SmmuDevice, ARM_SMMU_GR0_SMR ((UINT32)i)) & SMR_VALID)) {
          ArmSmmuGr0Write (&SmmuDevice, ARM_SMMU_GR0_S2CR ((UINT32)i),
                           (0u << S2CR_TYPE_SHIFT) | (UsbCb & S2CR_CBNDX_MASK));
          ArmSmmuGr0Write (&SmmuDevice, ARM_SMMU_GR0_SMR ((UINT32)i), SMR_VALID | 0x0000u);
          ArmInvalidateTlb ();
          break;
        }
      }
      if (NumContextBanks < 16) {
        ContextBank[NumContextBanks++] = UsbCb;
      }
    }
  }

  // Route PCIe0 Wi-Fi QCA6390 (SID 0x1C00 RC & 0x1C01 EP) via S2CR TYPE=TRANS (0)
  // to an unused low non-secure Context Bank (prefer CB6) with SCTLR.M=0 (1:1 pass-through).
  // Use two unmasked SMR entries (matching Linux sm8250 iommu-map) and verify readback.
  if (SmmuDevice.NumContextBanks > 6) {
    UINT32 PcieCb = 6u;
    for (UINT32 cand = 6u; cand < 16u && cand < SmmuDevice.NumContextBanks; cand++) {
      BOOLEAN Used = FALSE;
      for (UINT32 j = 0; j < NumContextBanks; j++) {
        if (ContextBank[j] == cand) {
          Used = TRUE;
          break;
        }
      }
      if (!Used) {
        PcieCb = cand;
        break;
      }
    }
    // Enable AArch64 Stage-1 (CBA2R.VA64 = 1) and Stage-1 bypass-S2 (CBAR.TYPE = 1, VMID = 0xFB) on PcieCb
    // so XNU EL1 (where GR1 is HYP-locked) can install a private Stage-1 IOVA 0xA0000000 arena on PcieCb.
    ArmSmmuGr1Write (&SmmuDevice, 0x800u + PcieCb * 4u, 1u);
    ArmSmmuGr1Write (&SmmuDevice, ARM_SMMU_GR1_CBAR (PcieCb),
                     ((CBAR_TYPE_S1_TRANS_S2_BYPASS & CBAR_TYPE_MASK) << CBAR_TYPE_SHIFT) | 0xFBu);
    ArmSmmuCbWrite (&SmmuDevice, PcieCb, 0x00u, 0xE0u); // SCTLR: M=0 until XNU enables Stage-1
    CONST UINT32 PcieSids[2] = { 0x1C00u, 0x1C01u };
    for (UINT32 s = 0; s < 2u; s++) {
      UINT32 Sid = PcieSids[s];
      BOOLEAN HasSid = FALSE;
      for (UINT32 i = 0; i < NumSmrg; i++) {
        UINT32 Smr = ArmSmmuGr0Read (&SmmuDevice, ARM_SMMU_GR0_SMR (i));
        if ((Smr & SMR_VALID) && (((Smr >> SMR_ID_SHIFT) & SMR_ID_MASK) == Sid)) {
          HasSid = TRUE;
          break;
        }
      }
      if (HasSid) {
        continue;
      }
      for (INT32 i = (INT32)NumSmrg - 1; i >= 0; i--) {
        if (!(ArmSmmuGr0Read (&SmmuDevice, ARM_SMMU_GR0_SMR ((UINT32)i)) & SMR_VALID)) {
          ArmSmmuGr0Write (&SmmuDevice, ARM_SMMU_GR0_S2CR ((UINT32)i),
                           (0u << S2CR_TYPE_SHIFT) | (PcieCb & S2CR_CBNDX_MASK));
          ArmSmmuGr0Write (&SmmuDevice, ARM_SMMU_GR0_SMR ((UINT32)i),
                           SMR_VALID | Sid);
          if ((ArmSmmuGr0Read (&SmmuDevice, ARM_SMMU_GR0_SMR ((UINT32)i)) & SMR_VALID) != 0u) {
            ArmInvalidateTlb ();
            break;
          }
        }
      }
    }
    if (NumContextBanks < 16) {
      ContextBank[NumContextBanks++] = PcieCb;
    }
  }

  // Route PCIe2 SDX55M 5G Baseband (17CB:0306, SID 0x1D00 RC & 0x1D01 EP) via S2CR TYPE=TRANS (0)
  // to an unused low non-secure Context Bank (prefer CB7) with CBA2R.VA64 = 1 and SCTLR.M = 0
  // until XNU EL1 (where GR1 is HYP-locked) installs a private Stage-1 IOVA arena on CB7.
  if (SmmuDevice.NumContextBanks > 7) {
    UINT32 Pcie2Cb = 7u;
    BOOLEAN FoundPcie2 = FALSE;
    for (UINT32 cand = 7u; cand < 16u && cand < SmmuDevice.NumContextBanks; cand++) {
      BOOLEAN Used = FALSE;
      for (UINT32 j = 0; j < NumContextBanks; j++) {
        if (ContextBank[j] == cand) {
          Used = TRUE;
          break;
        }
      }
      if (!Used) {
        Pcie2Cb = cand;
        FoundPcie2 = TRUE;
        break;
      }
    }
    if (FoundPcie2) {
      ArmSmmuGr1Write (&SmmuDevice, 0x800u + Pcie2Cb * 4u, 1u);
      ArmSmmuGr1Write (&SmmuDevice, ARM_SMMU_GR1_CBAR (Pcie2Cb),
                       ((CBAR_TYPE_S1_TRANS_S2_BYPASS & CBAR_TYPE_MASK) << CBAR_TYPE_SHIFT) | 0xFAu);
      ArmSmmuCbWrite (&SmmuDevice, Pcie2Cb, 0x00u, 0xE0u); // SCTLR: M=0 until XNU enables Stage-1
      CONST UINT32 Pcie2Sids[2] = { 0x1D00u, 0x1D01u };
      for (UINT32 s = 0; s < 2u; s++) {
        UINT32 Sid = Pcie2Sids[s];
        BOOLEAN HasSid = FALSE;
        for (UINT32 i = 0; i < NumSmrg; i++) {
          UINT32 Smr = ArmSmmuGr0Read (&SmmuDevice, ARM_SMMU_GR0_SMR (i));
          if ((Smr & SMR_VALID) && (((Smr >> SMR_ID_SHIFT) & SMR_ID_MASK) == Sid)) {
            HasSid = TRUE;
            break;
          }
        }
        if (HasSid) {
          continue;
        }
        for (INT32 i = (INT32)NumSmrg - 1; i >= 0; i--) {
          if (!(ArmSmmuGr0Read (&SmmuDevice, ARM_SMMU_GR0_SMR ((UINT32)i)) & SMR_VALID)) {
            ArmSmmuGr0Write (&SmmuDevice, ARM_SMMU_GR0_S2CR ((UINT32)i),
                             (0u << S2CR_TYPE_SHIFT) | (Pcie2Cb & S2CR_CBNDX_MASK));
            ArmSmmuGr0Write (&SmmuDevice, ARM_SMMU_GR0_SMR ((UINT32)i),
                             SMR_VALID | Sid);
            if ((ArmSmmuGr0Read (&SmmuDevice, ARM_SMMU_GR0_SMR ((UINT32)i)) & SMR_VALID) != 0u) {
              ArmInvalidateTlb ();
              break;
            }
          }
        }
      }
      if (NumContextBanks < 16) {
        ContextBank[NumContextBanks++] = Pcie2Cb;
      }
    }
  }

  // Route ADSP Q6ASM Audio (SID 0x1801, Linux sm8250.dtsi q6asmdai / fdt-live.dts msm-audio-ion)
  // via S2CR TYPE=TRANS (0) to an unused low non-secure Context Bank (prefer CB8) with SCTLR.M=0
  // (1:1 physical pass-through) so ADSP PCM DMA reads/writes do not fault in audio_process.
  if (SmmuDevice.NumContextBanks > 8) {
    UINT32 AudioCb = 8u;
    BOOLEAN FoundAudio = FALSE;
    for (UINT32 cand = 8u; cand < 16u && cand < SmmuDevice.NumContextBanks; cand++) {
      BOOLEAN Used = FALSE;
      for (UINT32 j = 0; j < NumContextBanks; j++) {
        if (ContextBank[j] == cand) {
          Used = TRUE;
          break;
        }
      }
      if (!Used) {
        AudioCb = cand;
        FoundAudio = TRUE;
        break;
      }
    }
    if (FoundAudio) {
      ArmSmmuGr1Write (&SmmuDevice, 0x800u + AudioCb * 4u, 1u);
      ArmSmmuGr1Write (&SmmuDevice, ARM_SMMU_GR1_CBAR (AudioCb),
                       ((CBAR_TYPE_S1_TRANS_S2_BYPASS & CBAR_TYPE_MASK) << CBAR_TYPE_SHIFT) | 0xF9u);
      ArmSmmuCbWrite (&SmmuDevice, AudioCb, 0x00u, 0xE0u); // SCTLR: M=0 (1:1 pass-through)
      CONST UINT32 BypassSids[] = { 0x1801u, 0x541u, 0x542u, 0x543u, 0x2100u, 0x2500u };
      BOOLEAN MappedAny = FALSE;
      for (UINT32 s = 0; s < ARRAY_SIZE (BypassSids); s++) {
        CONST UINT32 Sid = BypassSids[s];
        BOOLEAN HasSid = FALSE;
        for (UINT32 i = 0; i < NumSmrg; i++) {
          UINT32 Smr = ArmSmmuGr0Read (&SmmuDevice, ARM_SMMU_GR0_SMR (i));
          if ((Smr & SMR_VALID) && (((Smr >> SMR_ID_SHIFT) & SMR_ID_MASK) == Sid)) {
            HasSid = TRUE;
            break;
          }
        }
        if (!HasSid) {
          for (INT32 i = (INT32)NumSmrg - 1; i >= 0; i--) {
            if (!(ArmSmmuGr0Read (&SmmuDevice, ARM_SMMU_GR0_SMR ((UINT32)i)) & SMR_VALID)) {
              ArmSmmuGr0Write (&SmmuDevice, ARM_SMMU_GR0_S2CR ((UINT32)i),
                               (0u << S2CR_TYPE_SHIFT) | (AudioCb & S2CR_CBNDX_MASK));
              ArmSmmuGr0Write (&SmmuDevice, ARM_SMMU_GR0_SMR ((UINT32)i),
                               SMR_VALID | Sid);
              if ((ArmSmmuGr0Read (&SmmuDevice, ARM_SMMU_GR0_SMR ((UINT32)i)) & SMR_VALID) != 0u) {
                MappedAny = TRUE;
                break;
              }
            }
          }
        }
      }
      if (MappedAny) {
        ArmInvalidateTlb ();
      }
      if (NumContextBanks < 16) {
        ContextBank[NumContextBanks++] = AudioCb;
      }
    }
  }

  // Pre-route CAMSS IFE-lite 4 SIDs (0x800, 0x801, 0x840, 0x841) to an unused low non-secure
  // Context Bank (prefer CB9) with SCTLR.M=0 (1:1 pass-through) so XNU EL1 never writes HYP-locked GR0/GR1.
  if (SmmuDevice.NumContextBanks > 9) {
    UINT32 CamCb = 9u;
    BOOLEAN FoundCam = FALSE;
    for (UINT32 cand = 9u; cand < 16u && cand < SmmuDevice.NumContextBanks; cand++) {
      BOOLEAN Used = FALSE;
      for (UINT32 j = 0; j < NumContextBanks; j++) {
        if (ContextBank[j] == cand) {
          Used = TRUE;
          break;
        }
      }
      if (!Used) {
        CamCb = cand;
        FoundCam = TRUE;
        break;
      }
    }
    if (FoundCam) {
      ArmSmmuGr1Write (&SmmuDevice, 0x800u + CamCb * 4u, 1u);
      ArmSmmuGr1Write (&SmmuDevice, ARM_SMMU_GR1_CBAR (CamCb),
                       ((CBAR_TYPE_S1_TRANS_S2_BYPASS & CBAR_TYPE_MASK) << CBAR_TYPE_SHIFT) | 0xF8u);
      ArmSmmuCbWrite (&SmmuDevice, CamCb, 0x00u, 0xE0u); // SCTLR: M=0 (1:1 pass-through)
      CONST UINT32 CamSids[4] = { 0x800u, 0x801u, 0x840u, 0x841u };
      BOOLEAN MappedAny = FALSE;
      for (UINT32 s = 0; s < 4u; s++) {
        CONST UINT32 Sid = CamSids[s];
        BOOLEAN HasSid = FALSE;
        for (UINT32 i = 0; i < NumSmrg; i++) {
          UINT32 Smr = ArmSmmuGr0Read (&SmmuDevice, ARM_SMMU_GR0_SMR (i));
          if ((Smr & SMR_VALID) && (((Smr >> SMR_ID_SHIFT) & SMR_ID_MASK) == Sid)) {
            HasSid = TRUE;
            break;
          }
        }
        if (!HasSid) {
          for (INT32 i = (INT32)NumSmrg - 1; i >= 0; i--) {
            if (!(ArmSmmuGr0Read (&SmmuDevice, ARM_SMMU_GR0_SMR ((UINT32)i)) & SMR_VALID)) {
              ArmSmmuGr0Write (&SmmuDevice, ARM_SMMU_GR0_S2CR ((UINT32)i),
                               (0u << S2CR_TYPE_SHIFT) | (CamCb & S2CR_CBNDX_MASK));
              ArmSmmuGr0Write (&SmmuDevice, ARM_SMMU_GR0_SMR ((UINT32)i),
                               SMR_VALID | (0x400u << 16) | Sid);
              if ((ArmSmmuGr0Read (&SmmuDevice, ARM_SMMU_GR0_SMR ((UINT32)i)) & SMR_VALID) != 0u) {
                MappedAny = TRUE;
                break;
              }
              ArmSmmuGr0Write (&SmmuDevice, ARM_SMMU_GR0_SMR ((UINT32)i),
                               SMR_VALID | Sid);
              if ((ArmSmmuGr0Read (&SmmuDevice, ARM_SMMU_GR0_SMR ((UINT32)i)) & SMR_VALID) != 0u) {
                MappedAny = TRUE;
                break;
              }
            }
          }
        }
      }
      if (MappedAny) {
        ArmInvalidateTlb ();
      }
      if (NumContextBanks < 16) {
        ContextBank[NumContextBanks++] = CamCb;
      }
    }
  }
}

VOID
ArmSmmuDetach (
  IN CONST UINT16 *SkipStreams,
  IN UINT8         SkipStreamCount)
{
  EFI_STATUS                   Status;
  EFI_MEMORY_REGION_DESCRIPTOR SmmuRegion;

  // Locate "SMMU" Memory Region
  Status = LocateMemoryRegionByName ("SMMU", &SmmuRegion);
  if (EFI_ERROR (Status)) {
    return;
  }

  // Clear SMMU Device Variable
  ZeroMem ((VOID *)&SmmuDevice, sizeof (SmmuDevice));

  // Set SMMU Base Address
  SmmuDevice.BaseAddress = SmmuRegion.Address;

  // Get GR0_ID1
  UINT32 Id1 = ArmSmmuGr0Read (&SmmuDevice, ARM_SMMU_GR0_ID1);

  // Set Remaining SMMU Data
  SmmuDevice.PageShift       = (Id1 & ARM_SMMU_ID1_PAGESIZE) ? 16 : 12;
  SmmuDevice.NumPage         = 1 << ((READ_FIELD (ARM_SMMU_ID1_NUMPAGENDXB, Id1)) + 1);
  SmmuDevice.NumContextBanks = Id1 & ARM_SMMU_ID1_NUMCB_MASK;

  // Detach IOMMU Domains
  ArmSmmuDetachAll (SkipStreams, SkipStreamCount);
}
