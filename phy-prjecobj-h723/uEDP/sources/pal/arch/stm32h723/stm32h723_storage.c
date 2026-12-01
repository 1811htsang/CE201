#include "pal_storage.h"

#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include "fatfs.h"

#define PAL_STORAGE_MAX_OPEN_FILES 4U
#define PAL_STORAGE_PATH_CAPACITY  64U

typedef struct {
  FIL file;
  bool in_use;
} pal_storage_slot_t;

static pal_storage_slot_t file_slots[PAL_STORAGE_MAX_OPEN_FILES];
static bool storage_mounted;

static bool is_safe_relative_name(const char* name) {
  return name != NULL && name[0] != '\0' && name[0] != '/' &&
         strstr(name, "..") == NULL;
}

static pal_storage_slot_t* slot_from_handle(pal_storage_file_t handle) {
  for (size_t i = 0U; i < PAL_STORAGE_MAX_OPEN_FILES; ++i) {
    if (handle == (pal_storage_file_t)&file_slots[i] && file_slots[i].in_use) {
      return &file_slots[i];
    }
  }
  return NULL;
}

RETR_STAT pal_storage_mount(void) {
  if (storage_mounted) return STAT_OK;
  if (retSD != 0U || f_mount(&SDFatFS, (TCHAR const*)SDPath, 1U) != FR_OK) {
    return STAT_ERROR;
  }
  storage_mounted = true;
  return STAT_OK;
}

RETR_STAT pal_storage_unmount(void) {
  RETR_STAT status = STAT_OK;
  for (size_t i = 0U; i < PAL_STORAGE_MAX_OPEN_FILES; ++i) {
    if (file_slots[i].in_use) {
      if (f_close(&file_slots[i].file) != FR_OK) status = STAT_ERROR;
      file_slots[i].in_use = false;
    }
  }
  if (storage_mounted && f_mount(NULL, (TCHAR const*)SDPath, 0U) != FR_OK) {
    status = STAT_ERROR;
  }
  storage_mounted = false;
  return status;
}

RETR_STAT pal_storage_open(const char* name, uint32_t flags, pal_storage_file_t* handle) {
  pal_storage_slot_t* slot = NULL;
  char path[PAL_STORAGE_PATH_CAPACITY];
  BYTE mode = 0U;

  if (handle == NULL || !storage_mounted || !is_safe_relative_name(name)) return STAT_ERROR;
  *handle = NULL;
  if ((flags & PAL_STORAGE_READ) != 0U) mode |= FA_READ;
  if ((flags & PAL_STORAGE_WRITE) != 0U) mode |= FA_WRITE;
  if ((flags & PAL_STORAGE_TRUNCATE) != 0U) {
    mode = (BYTE)(FA_CREATE_ALWAYS | FA_WRITE);
  } else if ((flags & PAL_STORAGE_CREATE) != 0U) {
    mode = (BYTE)(mode | FA_OPEN_ALWAYS);
  }
  if (mode == 0U) return STAT_ERROR;

  for (size_t i = 0U; i < PAL_STORAGE_MAX_OPEN_FILES; ++i) {
    if (!file_slots[i].in_use) {
      slot = &file_slots[i];
      break;
    }
  }
  if (slot == NULL) return STAT_BUSY;

  int path_length = snprintf(path, sizeof(path), "%s/%s", SDPath, name);
  if (path_length < 0 || path_length >= (int)sizeof(path)) return STAT_ERROR;
  if (f_open(&slot->file, path, mode) != FR_OK) return STAT_ERROR;
  slot->in_use = true;
  *handle = slot;
  return STAT_OK;
}

RETR_STAT pal_storage_read(pal_storage_file_t handle, void* buffer, size_t capacity,
                           size_t* bytes_read) {
  pal_storage_slot_t* slot = slot_from_handle(handle);
  UINT bytes = 0U;
  if (bytes_read == NULL || (capacity > 0U && buffer == NULL) || slot == NULL) return STAT_ERROR;
  UINT request = (capacity > (size_t)UINT_MAX) ? UINT_MAX : (UINT)capacity;
  FRESULT result = f_read(&slot->file, buffer, request, &bytes);
  *bytes_read = (size_t)bytes;
  return (result == FR_OK) ? STAT_OK : STAT_ERROR;
}

RETR_STAT pal_storage_write(pal_storage_file_t handle, const void* buffer, size_t length,
                            size_t* bytes_written) {
  pal_storage_slot_t* slot = slot_from_handle(handle);
  UINT bytes = 0U;
  if (bytes_written == NULL || (length > 0U && buffer == NULL) || slot == NULL) return STAT_ERROR;
  UINT request = (length > (size_t)UINT_MAX) ? UINT_MAX : (UINT)length;
  FRESULT result = f_write(&slot->file, buffer, request, &bytes);
  *bytes_written = (size_t)bytes;
  return (result == FR_OK && bytes == request) ? STAT_OK : STAT_ERROR;
}

RETR_STAT pal_storage_close(pal_storage_file_t* handle) {
  pal_storage_slot_t* slot;
  RETR_STAT status;
  if (handle == NULL || *handle == NULL) return STAT_OK;
  slot = slot_from_handle(*handle);
  if (slot == NULL) return STAT_ERROR;
  status = (f_close(&slot->file) == FR_OK) ? STAT_OK : STAT_ERROR;
  slot->in_use = false;
  *handle = NULL;
  return status;
}
