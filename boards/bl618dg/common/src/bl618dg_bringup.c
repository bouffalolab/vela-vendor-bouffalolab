/****************************************************************************
 * vendor/bouffalolab/boards/bl618dg/common/src/bl618dg_bringup.c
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

#include <sys/types.h>

#include "bl618dg_board_common.h"
#include "bl618dg_systemreset.h"

#ifdef CONFIG_BL618DG_WDT
#  include "bl618dg_wdt.h"
#endif

/****************************************************************************
 * Public Functions
 ****************************************************************************/

/****************************************************************************
 * Name: bl618dg_bringup
 *
 * Description:
 *   Complete board initialization for NSH. UART0 is registered by the
 *   architecture serial hook and the ROMFS is mounted by NSH. Read the
 *   reset cause before WDT0 calibration and registration.
 *
 * Returned Value:
 *   Zero (OK) on success or a negated errno on failure.
 *
 ****************************************************************************/

int bl618dg_bringup(void)
{
#ifdef CONFIG_BOARDCTL_RESET_CAUSE
  bl618dg_reset_cause_initialize();
#endif

#ifdef CONFIG_BL618DG_WDT
  return bl618dg_wdt_initialize("/dev/watchdog0");
#else
  return OK;
#endif
}
