/* ----------------------------------------------------------------------------
Copyright (c) 2018-2021, Microsoft Research, Daan Leijen
This is free software; you can redistribute it and/or modify it under the
terms of the MIT license. A copy of the license can be found in the file
"LICENSE" at the root of this distribution.
-----------------------------------------------------------------------------*/

// ------------------------------------------------------------------------
// mi prefixed publi definitions of various Posix, Unix, and C++ functions
// for convenience and used when overriding these functions.
// ------------------------------------------------------------------------
#include "mimalloc.h"
#include "mimalloc/types.h"
#include "mimalloc/prim/os.h"
#include "mimalloc/prim/prim.h" // _mi_prim_getenv (environment access without the CRT lock)
#include "mimalloc/alloc/alloc.h"

// ------------------------------------------------------
// Posix & Unix functions definitions
// ------------------------------------------------------

#include <errno.h>
#include <stdlib.h>  // getenv

#ifdef _MSC_VER
#pragma warning(disable:4996)  // getenv _wgetenv
#endif

#ifndef EINVAL
#define EINVAL 22
#endif
#ifndef ENOMEM
#define ENOMEM 12
#endif

mi_decl_nodiscard size_t mi_malloc_good_size(size_t size) mi_attr_noexcept {
  return mi_good_size(size);
}

int mi_posix_memalign(void** p, size_t alignment, size_t size) {  // mi_attr_noexcept (issue #794)
  // Note: The spec dictates we should not modify `*p` on an error. (issue#27)
  // <http://man7.org/linux/man-pages/man3/posix_memalign.3.html>
  if (p == NULL) return EINVAL;
  // it is required that alignment is a power of 2 and a multiple of sizeof(void*)
  if (alignment<sizeof(void*) || !mi_is_power_of_two(alignment)) return EINVAL;  // not a power of 2
  void* q = mi_malloc_aligned(size, alignment);
  if (q==NULL && size != 0) return ENOMEM;
  mi_assert_internal(mi_is_aligned(q,alignment));
  *p = q;
  return 0;
}

mi_decl_nodiscard mi_decl_restrict void* mi_memalign(size_t alignment, size_t size) mi_attr_noexcept {
  void* p = mi_malloc_aligned(size, alignment);
  mi_assert_internal(mi_is_aligned(p,alignment));
  return p;
}

mi_decl_nodiscard mi_decl_restrict void* mi_valloc(size_t size) mi_attr_noexcept {
  return mi_memalign( _mi_os_page_size(), size );
}

mi_decl_nodiscard mi_decl_restrict void* mi_pvalloc(size_t size) mi_attr_noexcept {
  size_t psize = _mi_os_page_size();
  if (size >= SIZE_MAX - psize) { errno = ENOMEM; return NULL; } // overflow
  size_t asize = mi_align_up(size, psize);
  return mi_malloc_aligned(asize, psize);
}

mi_decl_nodiscard mi_decl_restrict void* mi_aligned_alloc(size_t alignment, size_t size) mi_attr_noexcept {
  // C11 requires the size to be an integral multiple of the alignment, see <https://en.cppreference.com/w/c/memory/aligned_alloc>.
  // unfortunately, it turns out quite some programs pass a size that is not an integral multiple so skip this check..
  /* if mi_unlikely((size & (alignment - 1)) != 0) { // C11 requires alignment>0 && integral multiple, see <https://en.cppreference.com/w/c/memory/aligned_alloc>
      #if MI_DEBUG > 0
      _mi_error_message(EOVERFLOW, "(mi_)aligned_alloc requires the size to be an integral multiple of the alignment (size %zu, alignment %zu)\n", size, alignment);
      #endif
      return NULL;
    }
  */
  // C11 also requires alignment to be a power-of-two (and > 0) which is checked in mi_malloc_aligned
  void* p = mi_malloc_aligned(size, alignment);
  mi_assert_internal(mi_is_aligned(p,alignment));
  return p;
}


mi_decl_nodiscard void* mi_reallocarray( void* p, size_t count, size_t size ) mi_attr_noexcept {  // BSD <https://man.freebsd.org/cgi/man.cgi?query=reallocarray>
  size_t total;
  if mi_unlikely(mi_count_size_overflow(count, size, &total)) return NULL;  // sets errno to ENOMEM (as required by POSIX)
  return mi_realloc(p,total);
}

mi_decl_nodiscard int mi_reallocarr( void* ptrp, size_t count, size_t size ) mi_attr_noexcept { // NetBSD <https://man.netbsd.org/reallocarr.3>
  mi_assert(ptrp != NULL);
  if (ptrp == NULL) {
    return (errno = EINVAL);
  }
  size_t total;
  if mi_unlikely(mi_count_size_overflow(count, size, &total)) {
    return (errno = EOVERFLOW);
  }
  void** op = (void**)ptrp;
  if (total == 0) {
    mi_free(*op);
    *op = NULL;
    return 0;
  }
  else {
    void* newp = mi_realloc(*op,total);
    if (newp == NULL) { return (errno = ENOMEM); }
    *op = newp;
    return 0;
  }
}

void* mi__expand(void* p, size_t newsize) mi_attr_noexcept {  // Microsoft
  void* res = mi_expand(p, newsize);
  if (res == NULL) { errno = ENOMEM; }
  return res;
}

mi_decl_nodiscard mi_decl_restrict wchar_t* mi_wcsdup(const wchar_t* s) mi_attr_noexcept {
  if (s==NULL) return NULL;
  size_t wlen;
  for(wlen = 0; s[wlen] != 0 && wlen < PTRDIFF_MAX; wlen++) { }  // prevent overflow on wlen+1
  size_t size;
  if (mi_mul_overflow(wlen+1, sizeof(wchar_t), &size) || size > PTRDIFF_MAX) { errno = ENOMEM; return NULL; }
  wchar_t* p = (wchar_t*)mi_malloc(size);
  if (p != NULL) {
    mi_memcpy(p,s,size);
  }
  return p;
}

mi_decl_nodiscard mi_decl_restrict unsigned char* mi_mbsdup(const unsigned char* s)  mi_attr_noexcept {
  return (unsigned char*)mi_strdup((const char*)s);
}

// Read one environment variable into `result` (nul terminated when it fits).
// Returns 1 when the value was copied (its length excluding the nul in `*plen`), 0 when the variable is
// not set (or the environment is not available), -1 on a real error, and -2 when `result_size` is too
// small. A set but empty variable ("NAME=") is copied as an empty string (like the CRT's `_dupenv_s`),
// while a not-set variable leaves `*buf == NULL` in the callers below.
//
// `getenv`/`_wgetenv` are not used: they take (or assume) the CRT environment lock and return a pointer
// into the CRT's environment block that a concurrent `_putenv`/`SetEnvironmentVariable` can invalidate.
// Instead:
//  - Windows (desktop): `GetEnvironmentVariableA/W` copies a consistent value without the CRT lock (it
//    also works before the CRT is initialized) and returns the length, so no extra scan is needed;
//  - elsewhere: the allocator's own `_mi_prim_getenv`, which walks the environment block where the
//    platform allows it (`environ` on Linux/macOS) and falls back to `getenv` otherwise. A concurrent
//    `setenv` from another thread stays inherently racy (POSIX has no atomic copy), but no CRT state is
//    touched and no pointer into the environment is kept alive;
//  - in a `MI_NO_GETENV` build every variable is reported as not set on every platform (that is the
//    purpose of the option), so the environment is never read there.
static int mi_env_read(const char* name, char* result, size_t result_size, size_t* plen) mi_attr_noexcept {
  #if MI_NO_GETENV
  MI_UNUSED(name); MI_UNUSED(result); MI_UNUSED(result_size);
  *plen = 0;
  return 0;  // not set: this build has no environment access
  #elif defined(_WIN32) && (!defined(WINAPI_FAMILY) || (WINAPI_FAMILY == WINAPI_FAMILY_DESKTOP_APP))
  if (result_size == 0 || result_size > (size_t)UINT32_MAX) return -1;
  result[0] = 0;
  SetLastError(0);
  const DWORD n = GetEnvironmentVariableA(name, result, (DWORD)result_size);
  if (n == 0) {
    const DWORD err = GetLastError();
    if (err == ERROR_ENVVAR_NOT_FOUND) return 0;  // not set
    if (err == 0) { *plen = 0; return 1; }  // set but empty ("NAME=")
    return -1;  // real error
  }
  if (n >= (DWORD)result_size) return -2;  // `n` is the required size including the terminating nul
  *plen = (size_t)n;
  return 1;
  #else
  const int res = _mi_prim_getenv(name, result, result_size);
  if (res == 1) { *plen = _mi_strlen(result); return 1; }
  if (res == 0) { *plen = 0; return 0; }  // not set
  if (res == -2) { return -2; }  // result_size too small
  return 0;  // -1: environment not available (preloading, environ == NULL) -> not set
  #endif
}

int mi_dupenv_s(char** buf, size_t* size, const char* name) mi_attr_noexcept {
  if (size != NULL) *size = 0;
  if (buf==NULL || name==NULL) return EINVAL;
  *buf = NULL;
  // try a stack buffer first (the common case) and grow on the heap only for long values
  char stackbuf[256];
  char* heapbuf = NULL;
  char* value = stackbuf;
  size_t cap = sizeof(stackbuf);
  size_t len = 0;
  int res = mi_env_read(name, value, cap, &len);
  while (res == -2) {
    if (cap > (MI_MAX_ALLOC_SIZE/2)) { mi_free(heapbuf); return ENOMEM; }  // absurdly long value
    cap *= 2;
    char* const p = (char*)mi_malloc(cap);
    if (p == NULL) { mi_free(heapbuf); return ENOMEM; }
    mi_free(heapbuf);
    heapbuf = p;
    value = heapbuf;
    res = mi_env_read(name, value, cap, &len);
  }
  int err = 0;
  if (res == 1) {
    // copy once into an exactly sized mimalloc buffer (the caller frees it with `mi_free`)
    char* const p = (char*)mi_malloc(len+1);
    if (p == NULL) { err = ENOMEM; }
    else {
      mi_memcpy(p, value, len+1);
      *buf = p;
      if (size != NULL) { *size = len+1; }
    }
  }
  else if (res == -1) { err = EINVAL; }  // real error; "not set" (0) leaves `*buf == NULL` and `*size == 0`
  mi_free(heapbuf);
  return err;
}

#if !defined(_WIN32) || (defined(WINAPI_FAMILY) && (WINAPI_FAMILY != WINAPI_FAMILY_DESKTOP_APP))
int mi_wdupenv_s(wchar_t** buf, size_t* size, const wchar_t* name) mi_attr_noexcept {
  if (size != NULL) *size = 0;
  if (buf==NULL || name==NULL) return EINVAL;
  *buf = NULL;
  return EINVAL;  // wide environment access is not supported on this platform
}
#else
// wide variant of `mi_env_read` (same semantics, Windows only)
static int mi_wenv_read(const wchar_t* name, wchar_t* result, size_t result_size, size_t* plen) mi_attr_noexcept {
  #if MI_NO_GETENV
  MI_UNUSED(name); MI_UNUSED(result); MI_UNUSED(result_size);
  *plen = 0;
  return 0;  // not set: this build has no environment access
  #else
  if (result_size == 0 || result_size > (size_t)UINT32_MAX) return -1;
  result[0] = 0;
  SetLastError(0);
  const DWORD n = GetEnvironmentVariableW(name, result, (DWORD)result_size);
  if (n == 0) {
    const DWORD err = GetLastError();
    if (err == ERROR_ENVVAR_NOT_FOUND) return 0;  // not set
    if (err == 0) { *plen = 0; return 1; }  // set but empty
    return -1;  // real error
  }
  if (n >= (DWORD)result_size) return -2;  // `n` is the required size including the terminating nul
  *plen = (size_t)n;
  return 1;
  #endif
}

int mi_wdupenv_s(wchar_t** buf, size_t* size, const wchar_t* name) mi_attr_noexcept {
  if (size != NULL) *size = 0;
  if (buf==NULL || name==NULL) return EINVAL;
  *buf = NULL;
  // `GetEnvironmentVariableW` copies a consistent value without the CRT environment lock
  // (`_wgetenv` + `wcsdup` would take it, and a concurrent `_wputenv` can free the `_wgetenv` result).
  wchar_t stackbuf[256];
  wchar_t* heapbuf = NULL;
  wchar_t* value = stackbuf;
  size_t cap = sizeof(stackbuf)/sizeof(stackbuf[0]);
  size_t len = 0;
  int res = mi_wenv_read(name, value, cap, &len);
  while (res == -2) {
    if (cap > (MI_MAX_ALLOC_SIZE/sizeof(wchar_t))/2) { mi_free(heapbuf); return ENOMEM; }
    cap *= 2;
    wchar_t* const p = (wchar_t*)mi_malloc(cap*sizeof(wchar_t));
    if (p == NULL) { mi_free(heapbuf); return ENOMEM; }
    mi_free(heapbuf);
    heapbuf = p;
    value = heapbuf;
    res = mi_wenv_read(name, value, cap, &len);
  }
  int err = 0;
  if (res == 1) {
    wchar_t* const p = (wchar_t*)mi_malloc((len+1)*sizeof(wchar_t));
    if (p == NULL) { err = ENOMEM; }
    else {
      mi_memcpy(p, value, (len+1)*sizeof(wchar_t));
      *buf = p;
      if (size != NULL) { *size = len+1; }
    }
  }
  else if (res == -1) { err = EINVAL; }  // real error; "not set" (0) leaves `*buf == NULL` and `*size == 0`
  mi_free(heapbuf);
  return err;
}
#endif

mi_decl_nodiscard void* mi_aligned_offset_recalloc(void* p, size_t newcount, size_t size, size_t alignment, size_t offset) mi_attr_noexcept { // Microsoft
  return (mi_recalloc_aligned_at)(p, newcount, size, alignment, offset);
}

mi_decl_nodiscard void* mi_aligned_recalloc(void* p, size_t newcount, size_t size, size_t alignment) mi_attr_noexcept { // Microsoft
  return (mi_recalloc_aligned)(p, newcount, size, alignment);
}
