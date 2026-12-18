/****************************************************************************
 * vendor/bouffalolab/boards/bl618dg/common/src/bl618dg_reset.c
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

#include <assert.h>

#include <nuttx/arch.h>
#include <nuttx/board.h>

#include "bl618dg_systemreset.h"

/****************************************************************************
 * Public Functions
 ****************************************************************************/

/****************************************************************************
 * Name: board_reset
 *
 * Description:
 *   Reset the board for BOARDIOC_RESET or after an assertion.  If reset
 *   cause reporting is enabled, record the reason for the next boot.
 *
 * Returned Value:
 *   Does not return.
 *
 ****************************************************************************/

#ifdef CONFIG_BOARDCTL_RESET
int board_reset(int status)
{
#ifdef CONFIG_BOARDCTL_RESET_CAUSE
  enum bl618dg_reset_reason_e reason = BL618DG_RESET_SOFTWARE;

#if CONFIG_BOARD_RESET_ON_ASSERT >= 1
  if (status == CONFIG_BOARD_ASSERT_RESET_VALUE)
    {
      reason = BL618DG_RESET_FATAL;
    }
#endif

  bl618dg_reset_reason_set(reason);
#endif

  up_systemreset();
  return 0;
}
#endif

#ifdef CONFIG_BOARDCTL_RESET_CAUSE
/****************************************************************************
 * Name: board_reset_cause
 *
 * Description:
 *   Map the reset reason saved at boot to the BOARDIOC_RESET_CAUSE
 *   cause and flag.
 *
 ****************************************************************************/

int board_reset_cause(struct boardioc_reset_cause_s *cause)
{
  DEBUGASSERT(cause != NULL);

  cause->flag = 0;

  switch (bl618dg_reset_cause_get())
    {
      case BL618DG_RESET_WATCHDOG:
        cause->cause = BOARDIOC_RESETCAUSE_SYS_RWDT;
        break;

      case BL618DG_RESET_FATAL:
        cause->cause = BOARDIOC_RESETCAUSE_CPU_SOFT;
        cause->flag = BOARDIOC_SOFTRESETCAUSE_ASSERT;
        break;

      case BL618DG_RESET_SOFTWARE:
        cause->cause = BOARDIOC_RESETCAUSE_CPU_SOFT;
        cause->flag = BOARDIOC_SOFTRESETCAUSE_USER_REBOOT;
        break;

      case BL618DG_RESET_UNKNOWN:
      default:
        cause->cause = BOARDIOC_RESETCAUSE_UNKOWN;
        break;
    }

  return OK;
}
#endif
