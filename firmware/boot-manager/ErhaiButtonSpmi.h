// SPDX-License-Identifier: BSD-2-Clause-Patent
// Read-only EFI observer. spmi-pmic-arb.c:1559-1660,1918-1922 and Alor's spmi@c426000, EE 0.
#ifndef ERHAI_BUTTON_SPMI_H
#define ERHAI_BUTTON_SPMI_H
#include "ErhaiBootBoard.h"

#if ERHAI_SPMI_MAJOR == 8
#define SPMI_APID_MAP_OFFSET  0x3000U
#define SPMI_MAX_APIDS        8192U
#define SPMI_COUNT_MASK       0x1FFFU
#define SPMI_PPID_SHIFT       0U
#define SPMI_PPID_MASK        0x1FFFU
#elif ERHAI_SPMI_MAJOR == 7
#define SPMI_APID_MAP_OFFSET  0x2000U
#define SPMI_MAX_APIDS        1024U
#define SPMI_COUNT_MASK       0x7FFU
#define SPMI_PPID_SHIFT       8U
#define SPMI_PPID_MASK        0xFFFU
#else
#error Unsupported SPMI layout
#endif
#define SPMI_OBSV_STRIDE      0x20U
#define SPMI_OBSV_CMD         0x00U
#define SPMI_OBSV_STATUS      0x08U
#define SPMI_OBSV_RDATA0      0x18U
#define SPMI_OP_EXT_READL     1U
#define SPMI_STATUS_DONE      0x01U
#define SPMI_STATUS_ERRORS    0x0EU
#define PMIC_REG_INT_RT_STS   0x10U

// Linux drivers/spmi/spmi-pmic-arb.c pmic_arb_wait_for_done (1000 us ceiling).
#define SPMI_POLL_LIMIT_US    1000U

STATIC EFI_STATUS FindEe0Apid(UINT16 Ppid, UINT32 Count, UINT16 *OutApid)
{
    BOOLEAN Found = FALSE;
    BOOLEAN Owned = FALSE;
    for (UINT32 i = 0; i < Count; ++i) {
        UINT32 Map = MmioRead32(ERHAI_SPMI_CORE + SPMI_APID_MAP_OFFSET + 4U * i);
        if (Map == 0 || ((Map >> SPMI_PPID_SHIFT) & SPMI_PPID_MASK) != Ppid) {
            continue;
        }
        UINT32 Owner = MmioRead32(ERHAI_SPMI_CONFIG + 4U * i) & 0x7U;
        if (!Found || Owner == 0) {
            *OutApid = (UINT16)i;
            Found    = TRUE;
            Owned    = (Owner == 0);
        }
    }
    return (Found && Owned) ? EFI_SUCCESS : EFI_ACCESS_DENIED;
}

STATIC EFI_STATUS SpmiObserverRead8(UINT16 Apid, UINT8 Reg, UINT8 *Value)
{
    if (Apid >= SPMI_MAX_APIDS) {
        return EFI_INVALID_PARAMETER;
    }
    UINTN Channel = ERHAI_SPMI_OBSERVER + (UINTN)SPMI_OBSV_STRIDE * Apid;
    MmioWrite32(Channel + SPMI_OBSV_CMD, (SPMI_OP_EXT_READL << 27) | ((UINT32)Reg << 4));
    // Polling ceiling matches Linux drivers/spmi/spmi-pmic-arb.c pmic_arb_wait_for_done.
    for (UINTN us = 0; us < SPMI_POLL_LIMIT_US; ++us) {
        UINT32 Status = MmioRead32(Channel + SPMI_OBSV_STATUS);
        if ((Status & SPMI_STATUS_DONE) != 0) {
            if ((Status & SPMI_STATUS_ERRORS) != 0) {
                return EFI_DEVICE_ERROR;
            }
            *Value = (UINT8)MmioRead32(Channel + SPMI_OBSV_RDATA0);
            return EFI_SUCCESS;
        }
        gBS->Stall(1);
    }
    return EFI_TIMEOUT;
}

#if ERHAI_SPMI_MAJOR == 8
// pinctrl-spmi-gpio.c and alor-pmic-overlay.dtsi:key_vol_up_default.
// A disabled or muxed pin can read low continuously. Never change the inherited pin state.
STATIC BOOLEAN ButtonGpioReady(UINT16 Apid)
{
  UINT8 Type, Subtype, Cfg[7];
  if (EFI_ERROR(SpmiObserverRead8(Apid, 0x04, &Type)) || Type != 0x10 ||
      EFI_ERROR(SpmiObserverRead8(Apid, 0x05, &Subtype))) {
    return FALSE;
  }
  for (UINT8 i = 0; i < 7; ++i) {
    if (EFI_ERROR(SpmiObserverRead8(Apid, 0x40 + i, &Cfg[i]))) {
      return FALSE;
    }
  }
  if (!(Cfg[6] & 0x80) || (Cfg[1] & 7) != 1 || (Cfg[2] & 7) != 0) {
    return FALSE;
  }
  if (Subtype >= 0x10 && Subtype <= 0x15) {
    return !(Cfg[0] & 3) && !(Cfg[4] & 15) && !(Cfg[3] & 0x80);
  }
  BOOLEAN Basic = Subtype == 1 || Subtype == 5 || Subtype == 9 || Subtype == 13;
  return Basic && !(Cfg[0] & 0x7E) && !(Cfg[3] & 15);
}
#endif

STATIC EFI_STATUS FindButtonChannels(UINT16 *Pon, UINT16 *Gpio)
{
  UINT32 Version  = MmioRead32(ERHAI_SPMI_CORE);
  UINT32 Features = MmioRead32(ERHAI_SPMI_CORE + 4U);
  UINT32 Count    = Features & SPMI_COUNT_MASK;
  if ((Version >> 28) != ERHAI_SPMI_MAJOR || Features == 0xFFFFFFFFU || Count == 0 || Count > SPMI_MAX_APIDS) {
    return EFI_UNSUPPORTED;
  }

    EFI_STATUS Status = FindEe0Apid(ERHAI_INPUT_PON_PPID, Count, Pon);
    if (EFI_ERROR(Status)) {
        return Status;
    }
    if (ERHAI_INPUT_GPIO_VOL_DOWN_BIT != 0 || ERHAI_INPUT_GPIO_VOL_UP_BIT != 0) {
        Status = FindEe0Apid(ERHAI_INPUT_GPIO_PPID, Count, Gpio);
        if (EFI_ERROR(Status)) {
            return Status;
        }
#if ERHAI_SPMI_MAJOR == 8
    if (!ButtonGpioReady(*Gpio)) {
      return EFI_DEVICE_ERROR;
    }
#endif
  }
  return EFI_SUCCESS;
}

#endif
