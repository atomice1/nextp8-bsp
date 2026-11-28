/*
 * io-open.c -- 
 *
 * Copyright (C) 2025 Chris January
 * Copyright (c) 2006 CodeSourcery Inc
 *
 * The authors hereby grant permission to use, copy, modify, distribute,
 * and license this software and its documentation for any purpose, provided
 * that existing copyright notices are retained in all copies and that this
 * notice is included verbatim in any distributions. No written agreement,
 * license, or royalty fee is required for any of the authorized uses.
 * Modifications to this software may be copyrighted by their authors
 * and need not follow the licensing terms described here, provided that
 * the new terms are clearly indicated on the first page of each file where
 * they apply.
 */

#include <sys/types.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <stdarg.h>
#include <string.h>
#include <stdio.h>
#include <errno.h>
#include "io.h"

/* Uncomment to log every open() and its result to the Pi UART console.
 * The name is printed before the open starts, so an open that never
 * returns (e.g. waiting on an error screen) is still visible. */
// #define IO_OPEN_DEBUG

#ifdef IO_OPEN_DEBUG
extern void _uart_write(const char *buf, size_t count);

static void io_open_debug_str(const char *str)
{
  _uart_write(str, strlen(str));
}

static void io_open_debug_result(int ret, int err)
{
  char num[32];
  if (ret < 0)
    snprintf(num, sizeof(num), " -> %d, errno %d\n", ret, err);
  else
    snprintf(num, sizeof(num), " -> fd %d\n", ret);
  io_open_debug_str(num);
}
#endif

/*
 * open -- Open a file.
 * input parameters:
 *   0 : fname ptr
 *   1 : fname length
 *   2 : flags
 *   3 : mode
 * output parameters:
 *   0 : result
 *   1 : errno
 */

int open (const char *fname, int flags, ...)
{
  va_list ap;
  int fd, ret, mode;
  uintptr_t data;

  va_start (ap, flags);
  mode = va_arg(ap, int);
  va_end(ap);

  _init_stdio();
  _init_fatfs();

  for (fd=0;fd<_NR_FILES;++fd)
    {
      if (_files[fd].ops == NULL)
        break;
    }
  if (fd == _NR_FILES)
    {
      errno = ENFILE;
      return -1;
    }
#ifdef IO_OPEN_DEBUG
  io_open_debug_str("\n[open] ");
  io_open_debug_str(fname);
  io_open_debug_str(" ...");
#endif
  ret = _fatfs_open(&_files[fd], fname, flags, mode);
#ifdef IO_OPEN_DEBUG
  io_open_debug_result(ret != 0 ? ret : fd, errno);
#endif
  if (ret != 0)
    return ret;
  return fd;
}
