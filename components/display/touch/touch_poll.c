/****************************************************************************
 * vendor/bouffalolab/components/display/touch/touch_poll.c
 *
 * Polled NuttX touchscreen lower half for the I2C touch controllers. The
 * controllers have no interrupt line on the boards that use them, so a
 * low-priority work reads them periodically, like the SDK's LVGL input
 * port (lv_port_indev.c touchpad_read). The device reports one point, or
 * optionally every contact the controller tracks.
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

#include <errno.h>
#include <stdbool.h>
#include <string.h>
#include <sys/param.h>

#include <nuttx/clock.h>
#include <nuttx/input/touchscreen.h>
#include <nuttx/kmalloc.h>
#include <nuttx/wqueue.h>

#include "touch_poll.h"

/****************************************************************************
 * Pre-processor Definitions
 ****************************************************************************/

#ifndef CONFIG_SCHED_LPWORK
#  error "The touch poll work needs CONFIG_SCHED_LPWORK"
#endif

/* Samples each reader of the device can queue */

#define TOUCH_POLL_NSAMPLES 8

/* Most points of a multi-point sample */

#define TOUCH_POLL_MAXPOINTS 5

/****************************************************************************
 * Private Types
 ****************************************************************************/

struct touch_poll_s
{
  struct touch_lowerhalf_s lower;  /* NuttX lower half, must be first */
  struct i2c_master_s *i2c;        /* Bus of the controller */
  const struct touch_chip_s *chip; /* Controller driver */
  struct work_s work;              /* Poll work */
  clock_t period;                  /* Poll period in ticks */
  touch_coord_t last;              /* Last reported position */
  bool down;                       /* A contact is reported */

  /* With more than one point (lower.maxpoint > 1) */

  uint8_t num;                     /* Contacts reported */

  /* Their IDs and last positions */

  touch_coord_t contacts[TOUCH_POLL_MAXPOINTS];
};

/* struct touch_sample_s with room for TOUCH_POLL_MAXPOINTS points */

begin_packed_struct struct touch_poll_data_s
{
  int32_t npoints;
  int32_t dummy;
  struct touch_point_s point[TOUCH_POLL_MAXPOINTS];
} end_packed_struct;

/* A multi-point sample being built */

struct touch_poll_sample_s
{
  struct touch_poll_data_s data;  /* The sample */
  uint8_t count;                  /* Points put in it */
};

/****************************************************************************
 * Private Functions
 ****************************************************************************/

static void touch_poll_report(struct touch_poll_s *priv, uint8_t flags)
{
  struct touch_sample_s sample;

  memset(&sample, 0, sizeof(sample));
  sample.npoints = 1;
  sample.point[0].flags = flags | TOUCH_ID_VALID | TOUCH_POS_VALID;
  sample.point[0].x = priv->last.coord_x;
  sample.point[0].y = priv->last.coord_y;
  sample.point[0].timestamp = touch_get_time();
  touch_event(priv->lower.priv, &sample);
}

/* With one point, follow the first point of each frame */

static void touch_poll_single(struct touch_poll_s *priv, uint8_t num,
                              const touch_coord_t *coord)
{
  if (num > 0)
    {
      if (!priv->down || coord->coord_x != priv->last.coord_x ||
          coord->coord_y != priv->last.coord_y)
        {
          priv->last = *coord;
          touch_poll_report(priv, priv->down ? TOUCH_MOVE : TOUCH_DOWN);
          priv->down = true;
        }
    }
  else if (priv->down)
    {
      touch_poll_report(priv, TOUCH_UP);
      priv->down = false;
    }
}

static int touch_poll_find(const touch_coord_t *coord, uint8_t num,
                           uint8_t id)
{
  uint8_t i;

  for (i = 0; i < num; i++)
    {
      if (coord[i].id == id)
        {
          return i;
        }
    }

  return -1;
}

static void touch_poll_put(struct touch_poll_sample_s *sample,
                           const touch_coord_t *coord, uint8_t flags,
                           uint64_t timestamp)
{
  struct touch_point_s *point = &sample->data.point[sample->count++];

  point->id = coord->id;
  point->flags = flags | TOUCH_ID_VALID | TOUCH_POS_VALID;
  point->x = coord->coord_x;
  point->y = coord->coord_y;
  point->timestamp = timestamp;
}

/* Every sample is maxpoint points long, used or not */

static void touch_poll_clear(struct touch_poll_s *priv,
                             struct touch_poll_sample_s *sample)
{
  memset(sample, 0, sizeof(*sample));
  sample->data.npoints = priv->lower.maxpoint;
}

static void touch_poll_send(struct touch_poll_s *priv,
                            struct touch_poll_sample_s *sample)
{
  touch_event(priv->lower.priv, (FAR struct touch_sample_s *)&sample->data);
  touch_poll_clear(priv, sample);
}

/* With more than one point, a sample holds every contact of the frame in
 * the controller's order, matched to the last frame by contact ID, then the
 * lost contacts (UP). When both do not fit, the remaining and the lost
 * contacts go first, then all the current ones; each part has at most as
 * many points as one frame.
 */

static void touch_poll_multi(struct touch_poll_s *priv, uint8_t num,
                             const touch_coord_t *coord)
{
  struct touch_poll_sample_s sample;
  uint64_t timestamp = touch_get_time();
  uint8_t maxpoint = priv->lower.maxpoint;
  uint8_t lost = 0;
  bool changed = false;
  bool split;
  uint8_t i;
  int j;

  for (i = 0; i < priv->num; i++)
    {
      if (touch_poll_find(coord, num, priv->contacts[i].id) < 0)
        {
          lost++;
        }
    }

  for (i = 0; i < num; i++)
    {
      j = touch_poll_find(priv->contacts, priv->num, coord[i].id);
      if (j < 0 || coord[i].coord_x != priv->contacts[j].coord_x ||
          coord[i].coord_y != priv->contacts[j].coord_y)
        {
          changed = true;
        }
    }

  if (lost == 0 && !changed)
    {
      return;
    }

  touch_poll_clear(priv, &sample);
  split = lost + num > maxpoint;

  for (i = 0; i < num; i++)
    {
      j = touch_poll_find(priv->contacts, priv->num, coord[i].id);
      if (j >= 0 || !split)
        {
          touch_poll_put(&sample, &coord[i],
                         j >= 0 ? TOUCH_MOVE : TOUCH_DOWN, timestamp);
        }
    }

  for (i = 0; i < priv->num; i++)
    {
      if (touch_poll_find(coord, num, priv->contacts[i].id) < 0)
        {
          touch_poll_put(&sample, &priv->contacts[i], TOUCH_UP, timestamp);
        }
    }

  if (split)
    {
      touch_poll_send(priv, &sample);
      for (i = 0; i < num; i++)
        {
          j = touch_poll_find(priv->contacts, priv->num, coord[i].id);
          touch_poll_put(&sample, &coord[i],
                         j >= 0 ? TOUCH_MOVE : TOUCH_DOWN, timestamp);
        }
    }

  if (sample.count > 0)
    {
      touch_poll_send(priv, &sample);
    }

  memcpy(priv->contacts, coord, num * sizeof(*coord));
  priv->num = num;
}

static void touch_poll_worker(void *arg)
{
  struct touch_poll_s *priv = arg;
  touch_coord_t coord[TOUCH_POLL_MAXPOINTS];
  uint8_t num = 0;

  if (priv->chip->read(priv->i2c, &num, coord, priv->lower.maxpoint) >= 0)
    {
      if (priv->lower.maxpoint > 1)
        {
          touch_poll_multi(priv, num, coord);
        }
      else
        {
          touch_poll_single(priv, num, &coord[0]);
        }
    }

  work_queue(LPWORK, &priv->work, touch_poll_worker, priv, priv->period);
}

/****************************************************************************
 * Public Functions
 ****************************************************************************/

int touch_poll_register(struct i2c_master_s *i2c,
                        const struct touch_chip_s *chip, const char *path,
                        bool multi, uint32_t period_ms)
{
  struct touch_poll_s *priv;
  int ret;

  if (chip->init(i2c) < 0)
    {
      return -ENODEV;
    }

  priv = kmm_zalloc(sizeof(*priv));
  if (priv == NULL)
    {
      return -ENOMEM;
    }

  priv->lower.maxpoint = multi ? MIN(chip->max_points, TOUCH_POLL_MAXPOINTS)
                               : 1;
  priv->i2c = i2c;
  priv->chip = chip;
  priv->period = MAX(MSEC2TICK(period_ms), 1);

  ret = touch_register(&priv->lower, path, TOUCH_POLL_NSAMPLES);
  if (ret < 0)
    {
      kmm_free(priv);
      return ret;
    }

  return work_queue(LPWORK, &priv->work, touch_poll_worker, priv,
                    priv->period);
}
