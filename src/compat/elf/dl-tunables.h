/* The glibc.malloc tunables, read from GLIBC_TUNABLES and the MALLOC_*
   environment variables when the library is set up.
   Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
   SPDX-License-Identifier: LGPL-2.1-or-later  */

#ifndef _HYMALLOC_DL_TUNABLES_H
#define _HYMALLOC_DL_TUNABLES_H

#include <stdbool.h>
#include <stdint.h>

typedef intmax_t tunable_num_t;
typedef union
{
  tunable_num_t numval;
  const char *strval;
} tunable_val_t;
typedef void (*tunable_callback_t) (tunable_val_t *);

/* Call CALLBACK with the value of glibc.malloc.NAME if it was set.  */
extern void hymalloc_tunable_get (const char *name,
				  tunable_callback_t callback) attribute_hidden;
/* Return whether glibc.malloc.NAME was set.  */
extern bool hymalloc_tunable_is_set (const char *name) attribute_hidden;

#define TUNABLE_CALLBACK(name) hymalloc_tunable_##name
#define TUNABLE_GET(id, type, callback) \
  hymalloc_tunable_get (#id, (callback))
#define TUNABLE_IS_INITIALIZED(id) hymalloc_tunable_is_set (#id)

#endif
