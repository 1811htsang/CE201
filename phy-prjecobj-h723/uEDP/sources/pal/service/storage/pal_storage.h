#ifndef UEDP_PAL_STORAGE_H
#define UEDP_PAL_STORAGE_H

#include <stddef.h>
#include <stdint.h>
#include "pal_core.h"

typedef void* pal_storage_file_t;

typedef enum {
  PAL_STORAGE_READ       = 1U << 0,
  PAL_STORAGE_WRITE      = 1U << 1,
  PAL_STORAGE_CREATE     = 1U << 2,
  PAL_STORAGE_TRUNCATE   = 1U << 3
} pal_storage_open_flags_t;

/* The application uses relative filenames. The platform backend chooses the
 * mounted medium/root directory and owns all FatFs/POSIX types. */
RETR_STAT pal_storage_mount(void);
RETR_STAT pal_storage_unmount(void);
RETR_STAT pal_storage_open(const char* name, uint32_t flags, pal_storage_file_t* file);
RETR_STAT pal_storage_read(pal_storage_file_t file, void* buffer, size_t capacity,
                           size_t* bytes_read);
RETR_STAT pal_storage_write(pal_storage_file_t file, const void* buffer, size_t length,
                            size_t* bytes_written);
RETR_STAT pal_storage_close(pal_storage_file_t* file);

#endif
