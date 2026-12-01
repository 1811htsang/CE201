#define _POSIX_C_SOURCE 200809L
#include "pal_storage.h"

#include <errno.h>
#include <stdbool.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#define PAL_STORAGE_MAX_OPEN_FILES 4U
#define PAL_STORAGE_PATH_CAPACITY  512U

static FILE* open_files[PAL_STORAGE_MAX_OPEN_FILES];
static char storage_root[PAL_STORAGE_PATH_CAPACITY];
static bool storage_mounted;
static pthread_mutex_t storage_mutex = PTHREAD_MUTEX_INITIALIZER;

static bool is_safe_relative_name(const char* name) {
  return name != NULL && name[0] != '\0' && name[0] != '/' &&
         strstr(name, "..") == NULL;
}

static FILE** find_free_slot(void) {
  for (size_t i = 0U; i < PAL_STORAGE_MAX_OPEN_FILES; ++i) {
    if (open_files[i] == NULL) return &open_files[i];
  }
  return NULL;
}

static FILE** find_file_slot(pal_storage_file_t file) {
  for (size_t i = 0U; i < PAL_STORAGE_MAX_OPEN_FILES; ++i) {
    if ((pal_storage_file_t)&open_files[i] == file && open_files[i] != NULL) {
      return &open_files[i];
    }
  }
  return NULL;
}

RETR_STAT pal_storage_mount(void) {
  const char* configured_root = getenv("UEDP_OUTPUT_DIR");
  struct stat info;
  int result;

  pthread_mutex_lock(&storage_mutex);
  if (storage_mounted) {
    pthread_mutex_unlock(&storage_mutex);
    return STAT_OK;
  }
  if (configured_root == NULL || configured_root[0] == '\0') {
    configured_root = "output";
  }
  if (snprintf(storage_root, sizeof(storage_root), "%s", configured_root) >=
      (int)sizeof(storage_root)) {
    pthread_mutex_unlock(&storage_mutex);
    return STAT_ERROR;
  }

  result = stat(storage_root, &info);
  if (result != 0 && errno == ENOENT) {
    result = mkdir(storage_root, 0775);
  }
  if (result != 0 || stat(storage_root, &info) != 0 || !S_ISDIR(info.st_mode)) {
    pthread_mutex_unlock(&storage_mutex);
    return STAT_ERROR;
  }

  storage_mounted = true;
  pthread_mutex_unlock(&storage_mutex);
  return STAT_OK;
}

RETR_STAT pal_storage_unmount(void) {
  RETR_STAT status = STAT_OK;
  pthread_mutex_lock(&storage_mutex);
  for (size_t i = 0U; i < PAL_STORAGE_MAX_OPEN_FILES; ++i) {
    if (open_files[i] != NULL) {
      if (fclose(open_files[i]) != 0) status = STAT_ERROR;
      open_files[i] = NULL;
    }
  }
  storage_mounted = false;
  pthread_mutex_unlock(&storage_mutex);
  return status;
}

RETR_STAT pal_storage_open(const char* name, uint32_t flags, pal_storage_file_t* file) {
  char path[PAL_STORAGE_PATH_CAPACITY];
  const char* mode;
  FILE** slot;

  if (file == NULL || !is_safe_relative_name(name)) return STAT_ERROR;
  *file = NULL;

  if ((flags & PAL_STORAGE_READ) != 0U && (flags & PAL_STORAGE_WRITE) != 0U) {
    mode = ((flags & PAL_STORAGE_TRUNCATE) != 0U) ? "w+b" : "r+b";
  } else if ((flags & PAL_STORAGE_WRITE) != 0U) {
    mode = ((flags & PAL_STORAGE_CREATE) != 0U) ? "wb" : "r+b";
  } else if ((flags & PAL_STORAGE_READ) != 0U) {
    mode = "rb";
  } else {
    return STAT_ERROR;
  }

  pthread_mutex_lock(&storage_mutex);
  if (!storage_mounted) {
    pthread_mutex_unlock(&storage_mutex);
    return STAT_ERROR;
  }
  int path_length = snprintf(path, sizeof(path), "%s/%s", storage_root, name);
  if (path_length < 0 || path_length >= (int)sizeof(path)) {
    pthread_mutex_unlock(&storage_mutex);
    return STAT_ERROR;
  }
  slot = find_free_slot();
  if (slot == NULL) {
    pthread_mutex_unlock(&storage_mutex);
    return STAT_BUSY;
  }
  *slot = fopen(path, mode);
  if (*slot == NULL && (flags & (PAL_STORAGE_CREATE | PAL_STORAGE_TRUNCATE)) != 0U &&
      (flags & PAL_STORAGE_READ) != 0U && (flags & PAL_STORAGE_TRUNCATE) == 0U) {
    *slot = fopen(path, "w+b");
  }
  if (*slot == NULL) {
    pthread_mutex_unlock(&storage_mutex);
    return STAT_ERROR;
  }
  *file = (pal_storage_file_t)slot;
  pthread_mutex_unlock(&storage_mutex);
  return STAT_OK;
}

RETR_STAT pal_storage_read(pal_storage_file_t file, void* buffer, size_t capacity,
                           size_t* bytes_read) {
  FILE** slot;
  if (bytes_read == NULL || (capacity > 0U && buffer == NULL)) return STAT_ERROR;
  *bytes_read = 0U;
  pthread_mutex_lock(&storage_mutex);
  slot = find_file_slot(file);
  if (slot == NULL) {
    pthread_mutex_unlock(&storage_mutex);
    return STAT_ERROR;
  }
  *bytes_read = fread(buffer, 1U, capacity, *slot);
  RETR_STAT status = ferror(*slot) ? STAT_ERROR : STAT_OK;
  pthread_mutex_unlock(&storage_mutex);
  return status;
}

RETR_STAT pal_storage_write(pal_storage_file_t file, const void* buffer, size_t length,
                            size_t* bytes_written) {
  FILE** slot;
  if (bytes_written == NULL || (length > 0U && buffer == NULL)) return STAT_ERROR;
  *bytes_written = 0U;
  pthread_mutex_lock(&storage_mutex);
  slot = find_file_slot(file);
  if (slot == NULL) {
    pthread_mutex_unlock(&storage_mutex);
    return STAT_ERROR;
  }
  *bytes_written = fwrite(buffer, 1U, length, *slot);
  RETR_STAT status = (*bytes_written == length && !ferror(*slot)) ? STAT_OK : STAT_ERROR;
  pthread_mutex_unlock(&storage_mutex);
  return status;
}

RETR_STAT pal_storage_close(pal_storage_file_t* file) {
  FILE** slot;
  RETR_STAT status;
  if (file == NULL || *file == NULL) return STAT_OK;
  pthread_mutex_lock(&storage_mutex);
  slot = find_file_slot(*file);
  if (slot == NULL) {
    pthread_mutex_unlock(&storage_mutex);
    return STAT_ERROR;
  }
  status = (fclose(*slot) == 0) ? STAT_OK : STAT_ERROR;
  *slot = NULL;
  *file = NULL;
  pthread_mutex_unlock(&storage_mutex);
  return status;
}
