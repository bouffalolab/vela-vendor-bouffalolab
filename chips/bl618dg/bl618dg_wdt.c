/****************************************************************************
 * vendor/bouffalolab/chips/bl618dg/bl618dg_wdt.c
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
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 *
 ****************************************************************************/

/****************************************************************************
 * Included Files
 ****************************************************************************/

#include <nuttx/config.h>

#include <assert.h>
#include <debug.h>
#include <errno.h>
#include <inttypes.h>
#include <stdint.h>

#include <nuttx/arch.h>
#include <nuttx/clock.h>
#include <nuttx/irq.h>
#include <nuttx/mutex.h>
#include <nuttx/spinlock.h>
#include <nuttx/timers/watchdog.h>

#include "bl618dg_lhal.h"
#include "bflb_clock.h"
#include "bflb_irq.h"
#include "bflb_wdg.h"
#include "bl618dg_wdt.h"
#include "hardware/timer_reg.h"

/****************************************************************************
 * Pre-processor Definitions
 ****************************************************************************/

/* WDT clock: the nominal 32768 Hz source with divider 31 gives 1024 Hz.
 * The compare value register is 16 bit.
 */

#define BL618DG_WDT_CLKSRC     WDG_CLKSRC_32K
#define BL618DG_WDT_CLKDIV     31
#define BL618DG_WDT_HZ         1024
#define BL618DG_WDT_MAXTICKS   0xffff
#define BL618DG_WDT_MAXTIMEOUT ((BL618DG_WDT_MAXTICKS * 1000) / \
                                BL618DG_WDT_HZ)

/* The upper half ignores errors from settimeout() during registration.
 * Its default ping period is half the timeout in whole seconds.
 */

#ifdef CONFIG_WATCHDOG_AUTOMONITOR
#  if CONFIG_WATCHDOG_AUTOMONITOR_TIMEOUT < 1 || \
      CONFIG_WATCHDOG_AUTOMONITOR_TIMEOUT > BL618DG_WDT_MAXTIMEOUT / 1000
#    error "WDT0 automonitor timeout must be 1 to 63 seconds"
#  endif
#  if defined(CONFIG_WATCHDOG_AUTOMONITOR_BY_WDOG) && \
      (CONFIG_WATCHDOG_AUTOMONITOR_PING_INTERVAL >= \
       CONFIG_WATCHDOG_AUTOMONITOR_TIMEOUT || \
       CONFIG_WATCHDOG_AUTOMONITOR_TIMEOUT == 1)
#    error "WDT0 requires a nonzero feed interval shorter than its timeout"
#  endif
#endif

/****************************************************************************
 * Private Types
 ****************************************************************************/

/* This structure provides the private representation of the "lower-half"
 * driver state structure.  This structure must be cast-compatible with the
 * well-known watchdog_lowerhalf_s structure.
 */

struct bl618dg_wdt_lowerhalf_s
{
  const struct watchdog_ops_s *ops; /* Lower half operations */
  struct bflb_device_s *wdg;        /* LHAL WDT device */
  uint16_t timeout;                 /* Current timeout in milliseconds */
  clock_t lastreset;                /* System ticks at last counter reset */
  bool started;                     /* True: timer has been started */
#ifdef CONFIG_BL618DG_WDT_CAPTURE
  xcpt_t handler;                   /* Capture callback */
  void *upper;                      /* Watchdog upper-half handle */
#endif
};

/****************************************************************************
 * Private Function Prototypes
 ****************************************************************************/

static int bl618dg_wdt_start(struct watchdog_lowerhalf_s *lower);
static int bl618dg_wdt_stop(struct watchdog_lowerhalf_s *lower);
static int bl618dg_wdt_keepalive(struct watchdog_lowerhalf_s *lower);
static int bl618dg_wdt_getstatus(struct watchdog_lowerhalf_s *lower,
                                 struct watchdog_status_s *status);
static int bl618dg_wdt_settimeout(struct watchdog_lowerhalf_s *lower,
                                  uint32_t timeout);
#ifdef CONFIG_BL618DG_WDT_CAPTURE
static xcpt_t bl618dg_wdt_capture(struct watchdog_lowerhalf_s *lower,
                                  xcpt_t handler);
static int bl618dg_wdt_handler(int irq, void *context, void *arg);
#endif

/****************************************************************************
 * Private Data
 ****************************************************************************/

static const struct watchdog_ops_s g_bl618dg_wdtops =
{
  .start      = bl618dg_wdt_start,
  .stop       = bl618dg_wdt_stop,
  .keepalive  = bl618dg_wdt_keepalive,
  .getstatus  = bl618dg_wdt_getstatus,
  .settimeout = bl618dg_wdt_settimeout,
#ifdef CONFIG_BL618DG_WDT_CAPTURE
  .capture    = bl618dg_wdt_capture,
#else
  .capture    = NULL,
#endif
  .ioctl      = NULL,
};

static mutex_t g_bl618dg_wdt_lock = NXMUTEX_INITIALIZER;
static bool g_bl618dg_wdt_registered;

static struct bl618dg_wdt_lowerhalf_s g_bl618dg_wdtdev =
{
  .ops       = &g_bl618dg_wdtops,
  .wdg       = NULL,
  .timeout   = BL618DG_WDT_MAXTIMEOUT,
  .lastreset = 0,
  .started   = false,
#ifdef CONFIG_BL618DG_WDT_CAPTURE
  .handler   = NULL,
  .upper     = NULL,
#endif
};

/****************************************************************************
 * Private Functions
 ****************************************************************************/

#ifdef CONFIG_BL618DG_WDT_CAPTURE
/****************************************************************************
 * Name: bl618dg_wdt_set_action
 *
 * Description:
 *   Select the action taken when the WDT compare matches: interrupt
 *   (capture) or chip reset. The WMER write is unlocked with the access keys
 *   first.
 *
 * Input Parameters:
 *   priv - Pointer to the WDT lower-half driver state.
 *   capture - True: raise an interrupt only; false: reset the chip.
 *
 * Returned Value:
 *   None
 *
 ****************************************************************************/

static void bl618dg_wdt_set_action(
  struct bl618dg_wdt_lowerhalf_s *priv, bool capture)
{
  uintptr_t base = priv->wdg->reg_base;
  uint32_t regval;

  putreg16(BL618DG_WDT_ACCESS_KEY1, base + TIMER_WFAR_OFFSET);
  putreg16(BL618DG_WDT_ACCESS_KEY2, base + TIMER_WSAR_OFFSET);
  regval = getreg32(base + TIMER_WMER_OFFSET);
  if (capture)
    {
      regval &= ~TIMER_WRIE;
    }
  else
    {
      regval |= TIMER_WRIE;
    }

  putreg32(regval, base + TIMER_WMER_OFFSET);
}
#endif

/****************************************************************************
 * Name: bl618dg_wdt_clear_irq
 *
 * Description:
 *   Clear the WDT compare interrupt flag and, when capture support is
 *   enabled, the pending interrupt at the interrupt controller.
 *
 * Input Parameters:
 *   priv - Pointer to the WDT lower-half driver state.
 *
 * Returned Value:
 *   None
 *
 ****************************************************************************/

static void bl618dg_wdt_clear_irq(
  struct bl618dg_wdt_lowerhalf_s *priv)
{
  bflb_wdg_compint_clear(priv->wdg);
#ifdef CONFIG_BL618DG_WDT_CAPTURE
  bflb_irq_clear_pending(priv->wdg->irq_num);
#endif
}

/****************************************************************************
 * Name: bl618dg_wdt_ms_to_ticks
 *
 * Description:
 *   Convert a timeout in milliseconds to WDT compare ticks at the 1024 Hz
 *   WDT clock, rounding up.
 *
 * Input Parameters:
 *   timeout - Timeout in milliseconds.
 *
 * Returned Value:
 *   The compare value in WDT clock ticks, truncated to 16 bits.
 *
 ****************************************************************************/

static uint16_t bl618dg_wdt_ms_to_ticks(uint32_t timeout)
{
  uint32_t ticks = (timeout * BL618DG_WDT_HZ + 999) / 1000;

  return (uint16_t)ticks;
}

/****************************************************************************
 * Name: bl618dg_wdt_configure
 *
 * Description:
 *   Program the WDT with the 32 kHz clock source and divider, the compare
 *   value derived from priv->timeout, and interrupt mode if a capture
 *   handler is set, otherwise reset mode.
 *
 * Input Parameters:
 *   priv - Pointer to the WDT lower-half driver state.
 *
 * Returned Value:
 *   None
 *
 ****************************************************************************/

static void bl618dg_wdt_configure(struct bl618dg_wdt_lowerhalf_s *priv)
{
  struct bflb_wdg_config_s cfg;

  cfg.clock_source = BL618DG_WDT_CLKSRC;
  cfg.clock_div    = BL618DG_WDT_CLKDIV;
  cfg.comp_val     = bl618dg_wdt_ms_to_ticks(priv->timeout);
#ifdef CONFIG_BL618DG_WDT_CAPTURE
  cfg.mode         = priv->handler != NULL ? WDG_MODE_INTERRUPT :
                                               WDG_MODE_RESET;
#else
  cfg.mode         = WDG_MODE_RESET;
#endif
  bflb_wdg_init(priv->wdg, &cfg);
}

/****************************************************************************
 * Name: bl618dg_wdt_arm
 *
 * Description:
 *   Program and start the stopped WDT0 with interrupts locked. Both
 *   START and a live timeout change begin a fresh countdown.
 *
 ****************************************************************************/

static void bl618dg_wdt_arm(struct bl618dg_wdt_lowerhalf_s *priv)
{
  bl618dg_wdt_configure(priv);
  bl618dg_wdt_clear_irq(priv);
  bflb_wdg_reset_countervalue(priv->wdg);
  priv->lastreset = clock_systime_ticks();
  bflb_wdg_start(priv->wdg);
#ifdef CONFIG_BL618DG_WDT_CAPTURE
  if (priv->handler != NULL)
    {
      up_enable_irq(BL618DG_IRQ_NUM_WDG);
    }
#endif
}

/****************************************************************************
 * Name: bl618dg_wdt_start
 *
 * Description:
 *   Start the watchdog timer, resetting the counter to the current timeout.
 *
 * Input Parameters:
 *   lower - A pointer to the publicly visible representation of the
 *           "lower-half" driver state structure.
 *
 * Returned Value:
 *   Zero (OK) on success or a negated errno value on failure (-EBUSY if
 *   the watchdog is already started).
 *
 ****************************************************************************/

static int bl618dg_wdt_start(struct watchdog_lowerhalf_s *lower)
{
  struct bl618dg_wdt_lowerhalf_s *priv =
    (struct bl618dg_wdt_lowerhalf_s *)lower;
  irqstate_t flags;

  DEBUGASSERT(priv != NULL && priv->wdg != NULL);

  flags = enter_critical_section();

  if (priv->started)
    {
      leave_critical_section(flags);
      return -EBUSY;
    }

  bl618dg_wdt_arm(priv);
  priv->started = true;

  leave_critical_section(flags);

  return OK;
}

/****************************************************************************
 * Name: bl618dg_wdt_stop
 *
 * Description:
 *   Stop the watchdog timer.
 *
 * Input Parameters:
 *   lower - A pointer to the publicly visible representation of the
 *           "lower-half" driver state structure.
 *
 * Returned Values:
 *   Zero on success or a negated errno value on failure.
 *
 ****************************************************************************/

static int bl618dg_wdt_stop(struct watchdog_lowerhalf_s *lower)
{
  struct bl618dg_wdt_lowerhalf_s *priv =
    (struct bl618dg_wdt_lowerhalf_s *)lower;
  irqstate_t flags;

  DEBUGASSERT(priv != NULL && priv->wdg != NULL);

  flags = enter_critical_section();

#ifdef CONFIG_BL618DG_WDT_CAPTURE
  up_disable_irq(BL618DG_IRQ_NUM_WDG);
#endif
  bflb_wdg_stop(priv->wdg);
  bl618dg_wdt_clear_irq(priv);
  priv->started = false;

  leave_critical_section(flags);

  return OK;
}

/****************************************************************************
 * Name: bl618dg_wdt_keepalive
 *
 * Description:
 *   Reset the watchdog timer to the current timeout value to prevent any
 *   imminent watchdog timeouts.  This is sometimes referred as "pinging"
 *   the watchdog timer or "petting the dog".
 *
 * Input Parameters:
 *   lower - A pointer to the publicly visible representation of the
 *           "lower-half" driver state structure.
 *
 * Returned Values:
 *   Zero on success or a negated errno value on failure.
 *
 ****************************************************************************/

static int bl618dg_wdt_keepalive(struct watchdog_lowerhalf_s *lower)
{
  struct bl618dg_wdt_lowerhalf_s *priv =
    (struct bl618dg_wdt_lowerhalf_s *)lower;
  irqstate_t flags;

  DEBUGASSERT(priv != NULL && priv->wdg != NULL);

  flags = enter_critical_section();

  if (priv->started)
    {
      bflb_wdg_reset_countervalue(priv->wdg);
      priv->lastreset = clock_systime_ticks();
    }

  leave_critical_section(flags);

  return OK;
}

/****************************************************************************
 * Name: bl618dg_wdt_getstatus
 *
 * Description:
 *   Get the current watchdog timer status.
 *
 * Input Parameters:
 *   lower  - A pointer to the publicly visible representation of the
 *            "lower-half" driver state structure.
 *   status - The location to return the watchdog status information.
 *
 * Returned Values:
 *   Zero on success or a negated errno value on failure.
 *
 ****************************************************************************/

static int bl618dg_wdt_getstatus(struct watchdog_lowerhalf_s *lower,
                                 struct watchdog_status_s *status)
{
  struct bl618dg_wdt_lowerhalf_s *priv =
    (struct bl618dg_wdt_lowerhalf_s *)lower;
  irqstate_t flags;
  clock_t elapsed;

  DEBUGASSERT(priv != NULL && status != NULL);

  flags = enter_critical_section();

  status->flags = WDFLAGS_RESET;
  if (priv->started)
    {
      status->flags |= WDFLAGS_ACTIVE;
    }

  /* Return the actual timeout in milliseconds */

  status->timeout = priv->timeout;

  /* Return the approximate time until the watchdog timer expiration */

  if (priv->started)
    {
      /* WVR may still expose the old count after WCR resets it, even when
       * that count is below the new compare value. Use the reset timestamp
       * to avoid reporting an increase while the read synchronizes.
       */

      elapsed = clock_systime_ticks() - priv->lastreset;
      status->timeleft = elapsed < MSEC2TICK(priv->timeout) ?
                         priv->timeout - TICK2MSEC(elapsed) : 0;
    }
  else
    {
      status->timeleft = priv->timeout;
    }

#ifdef CONFIG_BL618DG_WDT_CAPTURE
  if (priv->handler != NULL)
    {
      status->flags &= ~WDFLAGS_RESET;
      status->flags |= WDFLAGS_CAPTURE;
    }
#endif

  leave_critical_section(flags);
  return OK;
}

/****************************************************************************
 * Name: bl618dg_wdt_settimeout
 *
 * Description:
 *   Set a new timeout value (in milliseconds) for the watchdog timer.
 *
 * Input Parameters:
 *   lower   - A pointer to the publicly visible representation of the
 *             "lower-half" driver state structure.
 *   timeout - The new timeout value in milliseconds.
 *
 * Returned Values:
 *   Zero on success or a negated errno value on failure.
 *
 ****************************************************************************/

static int bl618dg_wdt_settimeout(struct watchdog_lowerhalf_s *lower,
                                  uint32_t timeout)
{
  struct bl618dg_wdt_lowerhalf_s *priv =
    (struct bl618dg_wdt_lowerhalf_s *)lower;
  irqstate_t flags;

  DEBUGASSERT(priv != NULL);

  /* Can this timeout be represented by the 16 bit compare value? */

  if (timeout < 1 || timeout > BL618DG_WDT_MAXTIMEOUT)
    {
      wderr("ERROR: Cannot represent timeout=%" PRIu32 "\n", timeout);
      return -ERANGE;
    }

  flags = enter_critical_section();

  priv->timeout = timeout;
  if (priv->started)
    {
#ifdef CONFIG_BL618DG_WDT_CAPTURE
      up_disable_irq(BL618DG_IRQ_NUM_WDG);
#endif
      bflb_wdg_stop(priv->wdg);
      bl618dg_wdt_arm(priv);
    }

  leave_critical_section(flags);

  return OK;
}

#ifdef CONFIG_BL618DG_WDT_CAPTURE
/****************************************************************************
 * Name: bl618dg_wdt_handler
 *
 * Description:
 *   WDT compare interrupt handler. Clear the interrupt flag and pending
 *   state, then invoke the registered capture handler with the upper-half
 *   handle.
 *
 * Input Parameters:
 *   irq - The IRQ number.
 *   context - The interrupt register context.
 *   arg - Pointer to the WDT lower-half driver state.
 *
 * Returned Value:
 *   OK is always returned.
 *
 ****************************************************************************/

static int bl618dg_wdt_handler(int irq, void *context, void *arg)
{
  struct bl618dg_wdt_lowerhalf_s *priv = arg;
  xcpt_t handler;
  void *upper;

  bl618dg_wdt_clear_irq(priv);
  handler = priv->handler;
  upper = priv->upper;
  if (handler != NULL)
    {
      handler(irq, context, upper);
    }

  return OK;
}

/****************************************************************************
 * Name: bl618dg_wdt_capture
 *
 * Description:
 *   Implement the watchdog_ops_s capture operation. Register or remove
 *   (NULL) the capture callback. If the WDT is running, switch the compare
 *   action between interrupt and reset accordingly and enable or disable the
 *   IRQ.
 *
 * Input Parameters:
 *   lower - A pointer to the publicly visible representation of the "lower-
 *       half" driver state structure.
 *   handler - The new capture handler, or NULL to restore reset mode.
 *
 * Returned Value:
 *   The previously registered handler, or NULL if none.
 *
 ****************************************************************************/

static xcpt_t bl618dg_wdt_capture(struct watchdog_lowerhalf_s *lower,
                                  xcpt_t handler)
{
  struct bl618dg_wdt_lowerhalf_s *priv =
    (struct bl618dg_wdt_lowerhalf_s *)lower;
  irqstate_t flags;
  xcpt_t oldhandler;

  flags = enter_critical_section();
  oldhandler = priv->handler;
  priv->handler = handler;
  if (priv->started)
    {
      up_disable_irq(BL618DG_IRQ_NUM_WDG);
      if ((oldhandler == NULL) != (handler == NULL))
        {
          bl618dg_wdt_clear_irq(priv);
          bl618dg_wdt_set_action(priv, handler != NULL);
        }

      if (handler != NULL)
        {
          up_enable_irq(BL618DG_IRQ_NUM_WDG);
        }
    }

  leave_critical_section(flags);
  return oldhandler;
}
#endif

/****************************************************************************
 * Public Functions
 ****************************************************************************/

/****************************************************************************
 * Name: bl618dg_wdt_initialize
 *
 * Description:
 *   Initialize the watchdog timer and register it as devpath. See the
 *   header file for the detailed contract.
 *
 * Input Parameters:
 *   devpath - The full path to the watchdog device.
 *
 * Returned Value:
 *   Zero (OK) on success or a negated errno value on failure.
 *
 ****************************************************************************/

int bl618dg_wdt_initialize(const char *devpath)
{
  struct bl618dg_wdt_lowerhalf_s *priv = &g_bl618dg_wdtdev;
  void *handle;
  int ret;

  DEBUGASSERT(devpath != NULL);

  /* A second BOARDIOC_INIT must not stop a running watchdog. */

  ret = nxmutex_lock(&g_bl618dg_wdt_lock);
  if (ret < 0)
    {
      return ret;
    }

  if (g_bl618dg_wdt_registered)
    {
      goto out;
    }

  priv->wdg = bflb_device_get_by_name(BFLB_NAME_WDT);
  if (priv->wdg == NULL)
    {
      ret = -ENODEV;
      goto out;
    }

#ifdef CONFIG_BL618DG_WDT_CAPTURE
  up_disable_irq(BL618DG_IRQ_NUM_WDG);
#endif

  PERIPHERAL_CLOCK_TIMER0_1_WDG_ENABLE();
  bflb_wdg_stop(priv->wdg);
  bl618dg_wdt_clear_irq(priv);

#ifdef CONFIG_BL618DG_WDT_CAPTURE
  ret = irq_attach(BL618DG_IRQ_NUM_WDG, bl618dg_wdt_handler, priv);
  if (ret < 0)
    {
      goto out;
    }
#endif

  handle = watchdog_register(devpath, (struct watchdog_lowerhalf_s *)priv);
  if (handle == NULL)
    {
#ifdef CONFIG_BL618DG_WDT_CAPTURE
      irq_detach(BL618DG_IRQ_NUM_WDG);
#endif
      ret = -ENODEV;
      goto out;
    }

#ifdef CONFIG_BL618DG_WDT_CAPTURE
  priv->upper = handle;
#endif

  g_bl618dg_wdt_registered = true;

out:
  nxmutex_unlock(&g_bl618dg_wdt_lock);
  return ret;
}
