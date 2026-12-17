/** @file
  ResetSystemLib for enuma (SM8250-AC / PM8150).

  Implements standard PSCI cold/warm/shutdown resets and routes
  ResetPlatformSpecific(..., L"bootloader") (and EFI_TIMEOUT watchdog resets)
  through PM8150 PON warm-fastboot + IMEM_RESTART_REASON + PS_HOLD so
  ramoops/AdvancedLogger survive and the tablet returns cleanly to fastboot.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <PiDxe.h>

#include <Library/ArmMonitorLib.h>
#include <Library/ArmSmcLib.h>
#include <Library/BaseLib.h>
#include <Library/IoLib.h>
#include <Library/ResetSystemLib.h>
#include <Library/TimerLib.h>

#include <IndustryStandard/ArmStdSmc.h>

#define SPMI_CORE              0x0C440000
#define SPMI_CHNLS             0x0C600000
#define SPMI_OBSRVR            0x0E600000
#define SPMI_CNFG              0x0C40A000
#define SPMI_EE                0
#define SPMI_VERSION_V5        0x50000000
#define SPMI_VERSION_V7        0x70000000
#define SPMI_FEATURES          0x04
#define SPMI_MAX_APIDS         512
#define SPMI_APID_MAP          0x900
#define SPMI_CNFG_OWNER        0x700
#define SPMI_OBS_EE_STRIDE     0x10000
#define SPMI_OBS_APID_STRIDE   0x80
#define SPMI_CHNL_APID_STRIDE  0x10000
#define SPMI_CMD               0x00
#define SPMI_STATUS            0x08
#define SPMI_WDATA0            0x10
#define SPMI_RDATA0            0x18
#define SPMI_OP_EXT_WRITEL     0
#define SPMI_OP_EXT_READL      1
#define SPMI_STATUS_DONE       BIT0
#define SPMI_STATUS_ERRORS     0x0E
#define SPMI_POLLS             100000

#define PON_PPID               0x008
#define PON_TYPE               0x04
#define PON_SUBTYPE            0x05
#define PON_PERIPH_TYPE        0x01
#define PON_GEN2_PRIMARY       0x04
#define PON_GEN2_SECONDARY     0x05
#define PON_PS_HOLD_RST_CTL    0x5A
#define PON_PS_HOLD_RST_CTL2   0x5B
#define PON_SOFT_RB_SPARE      0x8F
#define PON_RESET_EN           BIT7
#define PON_RESET_TYPE_MASK    0x0F
#define PON_WARM_RESET         0x01
#define PON_REASON_MASK        0xFE
#define PON_REASON_BOOTLOADER  (2 << 1)

#define PS_HOLD                0x0C264000
#define IMEM_RESTART_REASON    0x146BF65C
#define RESTART_BOOTLOADER     0x77665500

#define SCM_WDOG_DEBUG_OFF     0xC2000109
#define SCM_HALT_PMIC_ARB      0xC2000901
#define PSCI_SYSTEM_RESET      0x84000009

STATIC
EFI_STATUS
SpmiWait (
  IN UINTN  Channel
  )
{
  for (UINTN Poll = 0; Poll < SPMI_POLLS; Poll++) {
    UINT32 Status = MmioRead32 (Channel + SPMI_STATUS);
    if (Status & SPMI_STATUS_DONE) {
      return (Status & SPMI_STATUS_ERRORS) ? EFI_DEVICE_ERROR : EFI_SUCCESS;
    }
  }

  return EFI_TIMEOUT;
}

STATIC
EFI_STATUS
SpmiRead8 (
  IN  UINTN  Observer,
  IN  UINT8  Address,
  OUT UINT8  *Value
  )
{
  MmioWrite32 (Observer + SPMI_CMD, ((UINT32)SPMI_OP_EXT_READL << 27) | ((UINT32)Address << 4));
  EFI_STATUS Status = SpmiWait (Observer);
  if (!EFI_ERROR (Status)) {
    *Value = (UINT8)MmioRead32 (Observer + SPMI_RDATA0);
  }

  return Status;
}

STATIC
EFI_STATUS
SpmiWrite8 (
  IN UINTN  Channel,
  IN UINT8  Address,
  IN UINT8  Value
  )
{
  MmioWrite32 (Channel + SPMI_WDATA0, Value);
  MmioWrite32 (Channel + SPMI_CMD, ((UINT32)SPMI_OP_EXT_WRITEL << 27) | ((UINT32)Address << 4));
  return SpmiWait (Channel);
}

STATIC
EFI_STATUS
SpmiUpdate8 (
  IN UINTN  Observer,
  IN UINTN  Channel,
  IN UINT8  Address,
  IN UINT8  Mask,
  IN UINT8  Value
  )
{
  UINT8      Current;
  EFI_STATUS Status;

  Status = SpmiRead8 (Observer, Address, &Current);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  return SpmiWrite8 (Channel, Address, (UINT8)((Current & ~Mask) | (Value & Mask)));
}

STATIC
VOID
PreparePonWarmBootloader (
  VOID
  )
{
  UINT32 Version = MmioRead32 (SPMI_CORE);
  UINT32 Apids   = MmioRead32 (SPMI_CORE + SPMI_FEATURES) & 0x7FF;
  INTN   Apid    = -1;
  UINT8  Type    = 0;
  UINT8  Subtype = 0;

  if (Version < SPMI_VERSION_V5 || Version >= SPMI_VERSION_V7 || Apids == 0 || Apids > SPMI_MAX_APIDS) {
    return;
  }

  for (UINT32 Index = 0; Index < Apids; Index++) {
    UINT32 Map = MmioRead32 (SPMI_CORE + SPMI_APID_MAP + 4 * Index);
    if (Map == 0 || ((Map >> 8) & 0xFFF) != PON_PPID) {
      continue;
    }

    if (Apid < 0 || (MmioRead32 (SPMI_CNFG + SPMI_CNFG_OWNER + 4 * Index) & 7) == SPMI_EE) {
      Apid = Index;
    }
  }

  if (Apid < 0 || (MmioRead32 (SPMI_CNFG + SPMI_CNFG_OWNER + 4 * Apid) & 7) != SPMI_EE) {
    return;
  }

  UINTN Observer = SPMI_OBSRVR + SPMI_OBS_EE_STRIDE * SPMI_EE + SPMI_OBS_APID_STRIDE * Apid;
  UINTN Channel  = SPMI_CHNLS + SPMI_CHNL_APID_STRIDE * Apid;

  if (EFI_ERROR (SpmiRead8 (Observer, PON_TYPE, &Type)) ||
      EFI_ERROR (SpmiRead8 (Observer, PON_SUBTYPE, &Subtype))) {
    return;
  }

  if (Type != PON_PERIPH_TYPE || (Subtype != PON_GEN2_PRIMARY && Subtype != PON_GEN2_SECONDARY)) {
    return;
  }

  (VOID)SpmiUpdate8 (Observer, Channel, PON_SOFT_RB_SPARE, PON_REASON_MASK, PON_REASON_BOOTLOADER);

  UINT8 Enable = 0;
  if (!EFI_ERROR (SpmiRead8 (Observer, PON_PS_HOLD_RST_CTL2, &Enable))) {
    if (Enable & PON_RESET_EN) {
      (VOID)SpmiUpdate8 (Observer, Channel, PON_PS_HOLD_RST_CTL2, PON_RESET_EN, 0);
      MicroSecondDelay (350);
    }
    (VOID)SpmiUpdate8 (Observer, Channel, PON_PS_HOLD_RST_CTL, PON_RESET_TYPE_MASK, PON_WARM_RESET);
    if (Enable & PON_RESET_EN) {
      (VOID)SpmiUpdate8 (Observer, Channel, PON_PS_HOLD_RST_CTL2, PON_RESET_EN, PON_RESET_EN);
    }
  }
}

STATIC
BOOLEAN
IsBootloaderResetData (
  IN UINTN  DataSize,
  IN VOID   *ResetData OPTIONAL
  )
{
  CONST CHAR16  *Str;
  CONST CHAR16  Target[] = L"bootloader";

  if (ResetData == NULL || DataSize < sizeof (Target) - sizeof (CHAR16)) {
    return FALSE;
  }

  Str = (CONST CHAR16 *)ResetData;
  for (UINTN i = 0; Target[i] != L'\0'; i++) {
    CHAR16 C = Str[i];
    if (C >= L'A' && C <= L'Z') {
      C = (CHAR16)(C - L'A' + L'a');
    }
    if (C != Target[i]) {
      return FALSE;
    }
  }

  return TRUE;
}

STATIC
VOID
RebootToFastbootWarm (
  VOID
  )
{
  UINTN  ArgInfo;
  UINTN  Arg0;
  UINTN  Arg1;

  PreparePonWarmBootloader ();
  MmioWrite32 (IMEM_RESTART_REASON, RESTART_BOOTLOADER);

  // Brief settle so any framebuffer/ramoops lines are visible before reset
  MicroSecondDelay (1500000);

  ArgInfo = 2;
  Arg0    = 1;
  Arg1    = 0;
  ArmCallSmc3 (SCM_WDOG_DEBUG_OFF, &ArgInfo, &Arg0, &Arg1);

  ArgInfo = 1;
  Arg0    = 0;
  ArmCallSmc3 (SCM_HALT_PMIC_ARB, &ArgInfo, &Arg0, NULL);

  MmioWrite32 (PS_HOLD, 0);
  MicroSecondDelay (1000000);

  ArmCallSmc0 (PSCI_SYSTEM_RESET, NULL, NULL, NULL);
  CpuDeadLoop ();
}

VOID
EFIAPI
ResetCold (
  VOID
  )
{
  ARM_MONITOR_ARGS  Args;

  Args.Arg0 = ARM_SMC_ID_PSCI_SYSTEM_RESET;
  ArmMonitorCall (&Args);
}

VOID
EFIAPI
ResetWarm (
  VOID
  )
{
  ResetCold ();
}

VOID
EFIAPI
ResetShutdown (
  VOID
  )
{
  ARM_MONITOR_ARGS  Args;

  Args.Arg0 = ARM_SMC_ID_PSCI_SYSTEM_OFF;
  ArmMonitorCall (&Args);
}

VOID
EFIAPI
ResetPlatformSpecific (
  IN UINTN  DataSize,
  IN VOID   *ResetData
  )
{
  if (IsBootloaderResetData (DataSize, ResetData)) {
    RebootToFastbootWarm ();
  }

  ResetCold ();
}

VOID
EFIAPI
ResetSystem (
  IN EFI_RESET_TYPE  ResetType,
  IN EFI_STATUS      ResetStatus,
  IN UINTN           DataSize,
  IN VOID            *ResetData OPTIONAL
  )
{
  if (ResetType == EfiResetPlatformSpecific) {
    ResetPlatformSpecific (DataSize, ResetData);
    return;
  }

  if (ResetType == EfiResetCold && ResetStatus == EFI_TIMEOUT) {
    RebootToFastbootWarm ();
    return;
  }

  switch (ResetType) {
    case EfiResetWarm:
      ResetWarm ();
      break;

    case EfiResetCold:
      ResetCold ();
      break;

    case EfiResetShutdown:
      ResetShutdown ();
      return;

    default:
      return;
  }
}
