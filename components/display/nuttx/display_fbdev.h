/****************************************************************************
 * vendor/bouffalolab/components/display/nuttx/display_fbdev.h
 *
 * Licensed to the Apache Software Foundation (ASF) under one or more
 * contributor license agreements.  See the NOTICE file distributed with
 * this work for additional information regarding copyright ownership.
 * The ASF licenses this file to you under the Apache License, Version 2.0
 * (the "License"); you may not use this file except in compliance with
 * the License.  You may obtain a copy of the License at
 *
 *   http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or
 * implied.  See the License for the specific language governing
 * permissions and limitations under the License.
 *
 ****************************************************************************/

#ifndef __VENDOR_BOUFFALOLAB_COMPONENTS_DISPLAY_NUTTX_DISPLAY_FBDEV_H
#define __VENDOR_BOUFFALOLAB_COMPONENTS_DISPLAY_NUTTX_DISPLAY_FBDEV_H

/****************************************************************************
 * Included Files
 ****************************************************************************/

#include <nuttx/config.h>

#include <stdbool.h>

#include <nuttx/video/fb.h>

#include "display.h"

/****************************************************************************
 * Public Function Prototypes
 ****************************************************************************/

/****************************************************************************
 * Name: display_fbdev_initialize
 *
 * Description:
 *   Wrap an initialized GRAM display of the display framework as a NuttX
 *   frame buffer with two buffers (yres_virtual = 2 * yres), for
 *   up_fbgetvplane(). FBIOPAN_DISPLAY waits until the previous transfer
 *   has ended, starts sending the panned buffer with display_draw_async()
 *   and returns. A return of 0 only means that the pan was queued: a
 *   transfer that cannot start or that fails is logged, and the following
 *   pans send whole frames until one has been sent. With dirty and
 *   FB_UPDATE, a pan sends the rows that FBIO_UPDATE reported since the
 *   last pan instead of the whole buffer. Nothing is sent without a pan.
 *
 *   One writer reports its rows and then pans, one pan at a time; the pan
 *   queue then holds at most the last pan, so poll() always reports
 *   POLLOUT, which does not mean that a transfer has ended. Concurrent
 *   pans are not supported. The display event callback belongs to the
 *   frame buffer from then on. The bus must send pixels by DMA, or a pan
 *   waits for its own transfer.
 *
 * Input Parameters:
 *   display - Display that display_init() has brought up, in its final
 *             rotation.
 *   dirty   - Send only the reported rows (needs FB_UPDATE).
 *
 * Returned Value:
 *   The frame buffer, or NULL if the display is not an initialized GRAM
 *   display, its format has no NuttX equivalent, a frame does not fit one
 *   draw or memory is short.
 *
 ****************************************************************************/

struct fb_vtable_s *display_fbdev_initialize(display_t *display,
                                             bool dirty);

#endif /* __VENDOR_BOUFFALOLAB_COMPONENTS_DISPLAY_NUTTX_DISPLAY_FBDEV_H */
