#ifndef MPX_FFMPEG_XBOX_COMPAT_H
#define MPX_FFMPEG_XBOX_COMPAT_H

/*
 * Included ahead of every FFmpeg source in the nxdk image. nxdk has
 * _aligned_malloc() and _aligned_free() but no _aligned_realloc(), and FFmpeg's
 * SSE code needs 16-byte alignment.
 */
#ifndef __ASSEMBLER__
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define static_assert _Static_assert

static inline void *mpx_xbox_aligned_malloc(size_t size, size_t align) {
  if (size > SIZE_MAX - align - sizeof(size_t[2]))
    return NULL;
  uint8_t *raw = malloc(size + align + sizeof(size_t[2]));
  if (raw == NULL)
    return NULL;
  uintptr_t at = ((uintptr_t)raw + sizeof(size_t[2]) + align - 1u) &
                 ~((uintptr_t)align - 1u);
  size_t *head = (size_t *)at;
  head[-1] = (size_t)raw;
  head[-2] = size;
  return (void *)at;
}

static inline void mpx_xbox_aligned_free(void *ptr) {
  if (ptr != NULL)
    free((void *)((size_t *)ptr)[-1]);
}

static inline void *mpx_xbox_aligned_realloc(void *ptr, size_t size,
                                             size_t align) {
  void *next = mpx_xbox_aligned_malloc(size, align);
  if (next != NULL && ptr != NULL) {
    size_t old = ((size_t *)ptr)[-2];
    memcpy(next, ptr, old < size ? old : size);
    mpx_xbox_aligned_free(ptr);
  }
  return next;
}

#define _aligned_malloc mpx_xbox_aligned_malloc
#define _aligned_realloc mpx_xbox_aligned_realloc
#define _aligned_free mpx_xbox_aligned_free
#endif

#endif /* MPX_FFMPEG_XBOX_COMPAT_H */
