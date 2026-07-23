/*
 * Copyright 2026 The Jidō Renga Authors
 * SPDX-License-Identifier: MIT
 */

#include "crocus_monitor.h"

int
crocus_get_monitor_info(struct pipe_screen *pscreen, unsigned index,
                        struct pipe_driver_query_info *info)
{
   (void)pscreen;
   (void)index;
   (void)info;
   return 0;
}

int
crocus_get_monitor_group_info(struct pipe_screen *pscreen, unsigned index,
                              struct pipe_driver_query_group_info *info)
{
   (void)pscreen;
   (void)index;
   (void)info;
   return 0;
}

struct crocus_monitor_object *
crocus_create_monitor_object(struct crocus_context *ice, unsigned num_queries,
                             unsigned *query_types)
{
   (void)ice;
   (void)num_queries;
   (void)query_types;
   return NULL;
}

void
crocus_destroy_monitor_object(struct pipe_context *ctx,
                              struct crocus_monitor_object *monitor)
{
   (void)ctx;
   (void)monitor;
}

bool
crocus_begin_monitor(struct pipe_context *ctx,
                     struct crocus_monitor_object *monitor)
{
   (void)ctx;
   (void)monitor;
   return false;
}

bool
crocus_end_monitor(struct pipe_context *ctx,
                   struct crocus_monitor_object *monitor)
{
   (void)ctx;
   (void)monitor;
   return false;
}

bool
crocus_get_monitor_result(struct pipe_context *ctx,
                          struct crocus_monitor_object *monitor, bool wait,
                          union pipe_numeric_type_union *result)
{
   (void)ctx;
   (void)monitor;
   (void)wait;
   (void)result;
   return false;
}
