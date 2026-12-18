/****************************************************************************
 * vendor/bouffalolab/chips/bl618dg/bl618dg_systemreset.c
 *
 * Licensed to the Apache Software Foundation (ASF) under one or more
 * contributor license agreements.  See the NOTICE file distributed with
 * this work for additional information regarding copyright ownership.  The
 * ASF licenses this file to you under the Apache License, Version 2.0 (the
 * "License"); you may not use this file except in compliance with the
 * License.  You may obtain a copy of the License at
 *
 *   http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS, WITHOUT
 * WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.  See the
 * License for the specific language governing permissions and limitations
 * under the License.
 *
 ****************************************************************************/

/****************************************************************************
 * Included Files
 ****************************************************************************/

#include <nuttx/config.h>

#include <stddef.h>

#include <nuttx/arch.h>
#include <nuttx/irq.h>
#include <nuttx/spinlock.h>

#include <arch/barriers.h>

#include "bl618dg_systemreset.h"
#include "bl618dg_wdt.h"

#include "bl618dg_sdk.h"
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wstrict-prototypes"
#include "bflb_clock.h"
#include "bl618dg_aon.h"
#include "bl618dg_glb.h"
#include "bl618dg_hbn.h"
#include "bl618dg_lp.h"
#include "bl618dg_sys.h"
#include "hardware/timer_reg.h"
#pragma GCC diagnostic pop

/****************************************************************************
 * Pre-processor Definitions
 ****************************************************************************/

#ifdef CONFIG_BOARDCTL_RESET_CAUSE
/* The SDK stores its reset reason and check word in HBN RAM.  Keep
 * ordinary reboot records SDK-compatible.  DG's SDK has no assertion
 * reason, so use a separate check value with the SDK software reason.
 */

#define BL618DG_RESET_KEEP_REASON \
  (IOT2LP_PARA_ADDR + offsetof(iot2lp_para_t, reset_keep.reset_reason))
#define BL618DG_RESET_KEEP_CHECK \
  (IOT2LP_PARA_ADDR + offsetof(iot2lp_para_t, reset_keep.reset_reason_chk))
#define BL618DG_RESET_KEEP_CHK       0xbf1ba55au
#define BL618DG_RESET_KEEP_ASSERT   0x40e45aa5u
#endif

/****************************************************************************
 * Private Data
 ****************************************************************************/

#ifdef CONFIG_BOARDCTL_RESET_CAUSE
static enum bl618dg_reset_reason_e g_reset_cause = BL618DG_RESET_UNKNOWN;
static bool g_reset_cause_valid;
#endif

/****************************************************************************
 * Private Functions
 ****************************************************************************/

#ifdef CONFIG_BOARDCTL_RESET_CAUSE
/****************************************************************************
 * Name: bl618dg_read_reset_cause
 *
 * Description:
 *   Read and consume the WDT0 and AON watchdog flags and any retained
 *   software reset record.  A watchdog flag takes precedence.
 *
 ****************************************************************************/

static enum bl618dg_reset_reason_e bl618dg_read_reset_cause(void)
{
  uint32_t status;
  uint32_t reason;
  uint32_t check;
  bool watchdog;

  PERIPHERAL_CLOCK_TIMER0_1_WDG_ENABLE();
  status = getreg32(TIMER_BASE + TIMER_WSR_OFFSET);

  watchdog = (status & TIMER_WTS) != 0;
  if (watchdog)
    {
      /* The reset status is sticky. Clear it before the next boot. */

      putreg16(BL618DG_WDT_ACCESS_KEY1, TIMER_BASE + TIMER_WFAR_OFFSET);
      putreg16(BL618DG_WDT_ACCESS_KEY2, TIMER_BASE + TIMER_WSAR_OFFSET);
      putreg32(status & ~TIMER_WTS, TIMER_BASE + TIMER_WSR_OFFSET);
    }

  if (AON_Wdg_Status_Get() == SET)
    {
      AON_Wdg_Status_Clear();
      watchdog = true;
    }

  check = getreg32(BL618DG_RESET_KEEP_CHECK);
  reason = getreg32(BL618DG_RESET_KEEP_REASON);
  if (reason == BL_RST_SOFTWARE)
    {
      /* Consume the software record even if a watchdog also fired. */

      putreg32(0, BL618DG_RESET_KEEP_CHECK);
      UP_DSB();
      putreg32(0, BL618DG_RESET_KEEP_REASON);
    }

  if (watchdog)
    {
      return BL618DG_RESET_WATCHDOG;
    }

  if (reason == BL_RST_SOFTWARE)
    {
      if (check == (reason ^ BL618DG_RESET_KEEP_CHK))
        {
          return BL618DG_RESET_SOFTWARE;
        }

      if (check == (reason ^ BL618DG_RESET_KEEP_ASSERT))
        {
          return BL618DG_RESET_FATAL;
        }
    }

  return BL618DG_RESET_UNKNOWN;
}
#endif

/****************************************************************************
 * Public Functions
 ****************************************************************************/

#ifdef CONFIG_BOARDCTL_RESET_CAUSE
/****************************************************************************
 * Name: bl618dg_reset_cause_initialize
 *
 * Description:
 *   Capture the reset cause before WDT0 is configured.  Preserve the
 *   snapshot if BOARDIOC_INIT is issued again during this boot.
 *
 ****************************************************************************/

void bl618dg_reset_cause_initialize(void)
{
  irqstate_t flags;

  flags = enter_critical_section();
  if (!g_reset_cause_valid)
    {
      g_reset_cause = bl618dg_read_reset_cause();
      g_reset_cause_valid = true;
    }

  leave_critical_section(flags);
}

/****************************************************************************
 * Name: bl618dg_reset_cause_get
 *
 * Description:
 *   Return the boot-time reset cause without reading the hardware again.
 *
 ****************************************************************************/

enum bl618dg_reset_reason_e bl618dg_reset_cause_get(void)
{
  return g_reset_cause;
}

#ifdef CONFIG_BOARDCTL_RESET
/****************************************************************************
 * Name: bl618dg_reset_reason_set
 *
 * Description:
 *   Store a software or assertion reset record before resetting the chip.
 *
 ****************************************************************************/

void bl618dg_reset_reason_set(enum bl618dg_reset_reason_e reason)
{
  uint32_t check = BL618DG_RESET_KEEP_CHK;

  if (reason == BL618DG_RESET_FATAL)
    {
      check = BL618DG_RESET_KEEP_ASSERT;
    }

  putreg32(0, BL618DG_RESET_KEEP_CHECK);
  UP_DSB();
  putreg32(BL_RST_SOFTWARE, BL618DG_RESET_KEEP_REASON);
  UP_DSB();
  putreg32(BL_RST_SOFTWARE ^ check, BL618DG_RESET_KEEP_CHECK);
  UP_DSB();
}
#endif
#endif

/****************************************************************************
 * Name: up_systemreset
 *
 * Description:
 *   Switch the 32K clock to RC, wait 1 ms and power off the 32K crystal.
 *   Disable interrupts, software-reset the wireless blocks, wait 10 ms
 *   and trigger a software power-on reset.
 *
 * Returned Value:
 *   Does not return.
 *
 ****************************************************************************/

void up_systemreset(void)
{
  HBN_32K_Sel(HBN_32K_RC);
  up_mdelay(1);
  AON_Power_Off_Xtal_32K();

  up_irq_save();

  GLB_AHB_MCU_Software_Reset(GLB_AHB_MCU_SW_WIFI);
  GLB_AHB_MCU_Software_Reset(GLB_AHB_MCU_SW_BTDM);
  GLB_AHB_MCU_Software_Reset(GLB_AHB_MCU_SW_ZIGBEE);
  GLB_AHB_MCU_Software_Reset(GLB_AHB_MCU_SW_BLE2);
  GLB_AHB_MCU_Software_Reset(GLB_AHB_MCU_SW_ZIGBEE2);

  up_mdelay(10);
  GLB_SW_POR_Reset();

  for (; ; )
    {
    }
}
