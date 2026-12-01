/****************************************************************************
 * vendor/bouffalolab/components/display/nuttx/display_fbdev.c
 *
 * NuttX frame buffer (struct fb_vtable_s) with two buffers on top of a
 * GRAM display of the display framework: a pan sends the panned buffer
 * asynchronously.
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

/****************************************************************************
 * Included Files
 ****************************************************************************/

#include <nuttx/config.h>

#include <debug.h>
#include <errno.h>
#include <inttypes.h>
#include <stdbool.h>
#include <string.h>
#include <sys/param.h>

#include <nuttx/kmalloc.h>
#include <nuttx/nuttx.h>
#include <nuttx/semaphore.h>
#include <nuttx/video/fb.h>

#include "display_fbdev.h"

/****************************************************************************
 * Pre-processor Definitions
 ****************************************************************************/

/* Buffers, one after the other: yres_virtual is this many times yres */

#define DISPLAY_FBDEV_NBUFFERS 2

/****************************************************************************
 * Private Types
 ****************************************************************************/

struct display_fbdev_s
{
  struct fb_vtable_s vtable;  /* NuttX frame buffer, must be first */
  display_t *display;         /* Display of the framework */
  display_info_t info;        /* Display information */
  uint8_t fmt;                /* FB_FMT_* */
  uint8_t bpp;                /* Bits per pixel */
  fb_coord_t stride;          /* Bytes per row */
  uint8_t *fbmem;             /* The buffers */
  sem_t idle;                 /* Posted when no transfer is in flight */
  int result;                 /* Result of the last transfer */
  bool sent_full;             /* The last transfer was a whole frame */
  bool resync;                /* Panel may lack rows: send whole frames */
#ifdef CONFIG_FB_UPDATE
  bool dirty;                 /* Send only the rows FBIO_UPDATE reported */
  fb_coord_t first;           /* Rows that FBIO_UPDATE reported since */
  fb_coord_t last;            /* the last pan; none while first > last */
#endif
};

/****************************************************************************
 * Private Functions
 ****************************************************************************/

/* DRAW_DONE comes from the transfer-complete interrupt */

static void display_fbdev_event(display_t *display,
                                const display_event_t *event, void *ctx)
{
  struct display_fbdev_s *priv = ctx;

  if (event->type == DISPLAY_EVT_DRAW_DONE)
    {
      priv->result = event->result;
      nxsem_post(&priv->idle);
    }
}

static int display_fbdev_getvideoinfo(struct fb_vtable_s *vtable,
                                      struct fb_videoinfo_s *vinfo)
{
  struct display_fbdev_s *priv = (struct display_fbdev_s *)vtable;

  memset(vinfo, 0, sizeof(*vinfo));
  vinfo->fmt = priv->fmt;
  vinfo->xres = priv->info.width;
  vinfo->yres = priv->info.height;
  vinfo->nplanes = 1;
  return OK;
}

/* LVGL asks for display + 1 to find the second buffer: the same memory
 * tells it that the buffers are consecutive. pinfo->display is the
 * caller's.
 */

static int display_fbdev_getplaneinfo(struct fb_vtable_s *vtable,
                                      int planeno,
                                      struct fb_planeinfo_s *pinfo)
{
  struct display_fbdev_s *priv = (struct display_fbdev_s *)vtable;

  if (planeno != 0)
    {
      return -EINVAL;
    }

  pinfo->fbmem = priv->fbmem;
  pinfo->fblen = (size_t)priv->stride * priv->info.height *
                 DISPLAY_FBDEV_NBUFFERS;
  pinfo->stride = priv->stride;
  pinfo->bpp = priv->bpp;
  pinfo->xres_virtual = priv->info.width;
  pinfo->yres_virtual = priv->info.height * DISPLAY_FBDEV_NBUFFERS;
  pinfo->xoffset = 0;
  pinfo->yoffset = 0;
  return OK;
}

#ifdef CONFIG_FB_UPDATE
/* Only collect the rows for the next pan: the area is in the virtual
 * resolution, inside one buffer. Without dirty rows every pan sends the
 * whole frame and the area is ignored.
 */

static int display_fbdev_updatearea(struct fb_vtable_s *vtable,
                                    const struct fb_area_s *area)
{
  struct display_fbdev_s *priv = (struct display_fbdev_s *)vtable;
  fb_coord_t yres = priv->info.height;
  fb_coord_t first = area->y % yres;

  if (area->h == 0 || first + area->h > yres ||
      area->y + area->h > yres * DISPLAY_FBDEV_NBUFFERS)
    {
      return -EINVAL;
    }

  if (priv->dirty)
    {
      priv->first = MIN(priv->first, first);
      priv->last = MAX(priv->last, first + area->h - 1);
    }

  return OK;
}
#endif

static int display_fbdev_pandisplay(struct fb_vtable_s *vtable,
                                    struct fb_planeinfo_s *pinfo)
{
  struct display_fbdev_s *priv = (struct display_fbdev_s *)vtable;
  fb_coord_t yres = priv->info.height;
  display_area_t area;
  int ret;

  /* One writer reports its rows, then pans. Wait until the previous
   * transfer has ended, then take the previous pan off the queue: the
   * upper half queues every pan, a rejected one too, only after
   * pandisplay() returns, and a short transfer can end before that. With
   * one writer the queue then holds at most this pan.
   */

  nxsem_wait_uninterruptible(&priv->idle);
  if (priv->result < 0)
    {
      gerr("ERROR: frame transfer failed: %d\n", priv->result);
      priv->resync = true;
    }
  else if (priv->sent_full)
    {
      priv->resync = false;
    }

  priv->result = 0;
  priv->sent_full = false;

  if (fb_paninfo_count(vtable, FB_NO_OVERLAY) > 0)
    {
      fb_remove_paninfo(vtable, FB_NO_OVERLAY);
    }

  area.x = 0;
  area.y = 0;
  area.w = priv->info.width;
  area.h = yres;

#ifdef CONFIG_FB_UPDATE
  /* Whole rows keep the pixels contiguous in the buffer. After a failed
   * or rejected pan the panel may lack rows that later pans do not
   * report, so whole frames go until one has been sent.
   */

  if (priv->first <= priv->last && !priv->resync)
    {
      fb_coord_t align = MAX(priv->info.y_align, 1);

      area.y = priv->first - priv->first % align;
      area.h = MIN(ALIGN_UP(priv->last + 1, align), yres) - area.y;
    }

  priv->first = yres;
  priv->last = 0;
#endif

  if (pinfo->yoffset % yres != 0 ||
      pinfo->yoffset >= yres * DISPLAY_FBDEV_NBUFFERS)
    {
      ret = -EINVAL;
    }
  else
    {
      ret = display_draw_async(priv->display, &area,
                               priv->fbmem + (pinfo->yoffset + area.y) *
                               priv->stride,
                               (size_t)area.h * priv->stride);
    }

  if (ret < 0)
    {
      gerr("ERROR: pan of yoffset %" PRIu32 " not sent: %d\n",
           pinfo->yoffset, ret);
      priv->resync = true;
      nxsem_post(&priv->idle);
    }
  else
    {
      priv->sent_full = area.h == yres;
    }

  return ret;
}

/****************************************************************************
 * Public Functions
 ****************************************************************************/

struct fb_vtable_s *display_fbdev_initialize(display_t *display,
                                             bool dirty)
{
  struct display_fbdev_s *priv;
  display_info_t info;
  size_t frame;
  uint8_t fmt;
  uint8_t bpp;

  if (display_get_info(display, &info) < 0)
    {
      return NULL;
    }

  /* A video display needs the writer held off a buffer until the scanout
   * releases it. A failed pan cannot do that: the upper half drops the
   * return value and the writer draws into the other buffer next.
   */

  if (info.kind != DISPLAY_KIND_GRAM)
    {
      gerr("ERROR: video displays are not supported yet\n");
      return NULL;
    }

  switch (info.format)
    {
      case DISPLAY_FMT_RGB565:
        fmt = FB_FMT_RGB16_565;
        bpp = 16;
        break;

      case DISPLAY_FMT_RGB888:
        fmt = FB_FMT_RGB24;
        bpp = 24;
        break;

      case DISPLAY_FMT_XRGB8888:
        fmt = FB_FMT_RGB32;
        bpp = 32;
        break;

      default:
        return NULL;
    }

  /* A frame goes to the bus in one draw, which reads 32-bit words. The
   * bus of this display must send it by DMA: a CPU draw runs in the pan,
   * so nothing would be sent while the writer draws.
   */

  if (!info.dma)
    {
      gerr("ERROR: the bus of the display sends pixels by CPU\n");
      return NULL;
    }

  frame = (size_t)info.width * (bpp >> 3) * info.height;
  if (frame > info.max_draw_bytes ||
      (info.width * (bpp >> 3)) % sizeof(uint32_t) != 0)
    {
      gerr("ERROR: %zu-byte frame cannot be sent in one draw\n", frame);
      return NULL;
    }

  priv = kmm_zalloc(sizeof(*priv));
  if (priv == NULL)
    {
      return NULL;
    }

  priv->fbmem = kmm_memalign(MAX(info.buf_align, sizeof(uintptr_t)),
                             frame * DISPLAY_FBDEV_NBUFFERS);
  if (priv->fbmem == NULL)
    {
      kmm_free(priv);
      return NULL;
    }

  memset(priv->fbmem, 0, frame * DISPLAY_FBDEV_NBUFFERS);
  nxsem_init(&priv->idle, 0, 1);

  priv->vtable.getvideoinfo = display_fbdev_getvideoinfo;
  priv->vtable.getplaneinfo = display_fbdev_getplaneinfo;
  priv->vtable.pandisplay = display_fbdev_pandisplay;
#ifdef CONFIG_FB_UPDATE
  priv->vtable.updatearea = display_fbdev_updatearea;
  priv->dirty = dirty;
  priv->first = info.height;
#endif
  priv->display = display;
  priv->info = info;
  priv->fmt = fmt;
  priv->bpp = bpp;
  priv->stride = info.width * (bpp >> 3);

  if (display_set_callback(display, display_fbdev_event, priv) < 0)
    {
      nxsem_destroy(&priv->idle);
      kmm_free(priv->fbmem);
      kmm_free(priv);
      return NULL;
    }

  return &priv->vtable;
}
