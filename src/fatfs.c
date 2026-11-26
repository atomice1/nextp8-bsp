#ifndef ROM
#include <assert.h>
#endif
#include <sys/types.h>
#define DIR DIRENT_DIR
#include <dirent.h>
#undef DIR
#include <errno.h>
#include <stdbool.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "ff.h"
#include "io.h"
#include "nextp8.h"

#include <stdio.h>

#ifdef ROM
extern void _rom_fatal_error(const char *fn, int res);
#endif

int fresult2errno(FRESULT fr) {
    switch (fr) {
        case FR_OK:
            return 0;
        case FR_DISK_ERR:
            return EIO;
        case FR_INT_ERR:
            return EIO;
        case FR_NOT_READY:
            return EIO;
        case FR_NO_FILE:
            return ENOENT;
        case FR_NO_PATH:
            return ENOENT;
        case FR_INVALID_NAME:
            return ENAMETOOLONG;
        case FR_DENIED:
            return EACCES;
        case FR_EXIST:
            return EEXIST;
        case FR_INVALID_OBJECT:
            return EIO;
        case FR_WRITE_PROTECTED:
            return EACCES;
        case FR_INVALID_DRIVE:
            return ENOENT;
        case FR_NOT_ENABLED:
            return ENOENT;
        case FR_NO_FILESYSTEM:
            return ENOENT;
        case FR_MKFS_ABORTED:
            return EIO;
        case FR_TIMEOUT:
            return EIO;
        case FR_LOCKED:
            return EACCES;
        case FR_NOT_ENOUGH_CORE:
            return ENOMEM;
        case FR_TOO_MANY_OPEN_FILES:
            return ENFILE;
        case FR_INVALID_PARAMETER:
            return ENOSYS;
        default:
            return -1;
    }
}

/* FatFs's internal "file has been modified" flag (FA_MODIFIED in ff.c). */
#define FATFS_FA_MODIFIED 0x40

#ifndef ROM
/* Directory stream returned by opendir(). The FatFs DIR must come first so
   that the DIR * handed to callers points at the start of the block. */
struct fatfs_dir {
  DIR dir;
  struct dirent dirent;
  bool dotdot_returned;  /* the synthesised ".." entry has been returned */
};
#endif

static int fatfs_initialized;
static FATFS fs[2];
const char* VolumeStr[FF_VOLUMES] = {"D", "C"};

void _init_fatfs(void)
{
  FRESULT res;
  int boot_vol = 0;
  if (fatfs_initialized)
    return;
  fatfs_initialized = 1;
  for (int i=0;i<FF_VOLUMES;++i)
    {
      char volume_name[3] = {VolumeStr[i][0], ':', '\0'};
      res = f_mount(&fs[i], volume_name, 0);
      if (res != FR_OK)
        {
#ifdef ROM
          _rom_fatal_error("_init_fatfs", res);
#else
          _fatal_error("%s: error %d", volume_name, res);
#endif
        }
    }
}

int _fatfs_access(const char *pathname, int mode)
{
#ifdef ROM
  errno = ENOSYS;
  return -1;
#else
  FRESULT res;
  FILINFO info;
  res = f_stat(pathname, &info);
  if (res != FR_OK)
    {
      errno = fresult2errno(res);
      return -1;
    }
  return 0;
#endif
}

static int fatfs_close(struct _file *file)
{
  FRESULT res;
  res = f_close(&file->fil);
  if (res != FR_OK)
    {
      errno = fresult2errno(res);
      return -1;
    }
  return 0;
}

int _fatfs_closedir(DIR *dirp)
{
#ifdef ROM
  errno = ENOSYS;
  return -1;
#else
  struct fatfs_dir *d = (struct fatfs_dir *)dirp;
  FRESULT res = f_closedir(&d->dir);
  if (res != FR_OK)
    {
      errno = fresult2errno(res);
      return -1;
    }
  free(d);
  return 0;
#endif
}

static off_t fatfs_lseek(struct _file *file, off_t offset, int whence)
{
  FRESULT res;
  switch (whence) {
  case SEEK_SET:
    break;
  case SEEK_CUR:
    offset += f_tell(&file->fil);
    break;
  case SEEK_END:
    offset += f_size(&file->fil);
    break;
  }
  res = f_lseek(&file->fil, offset);
  if (res != FR_OK)
    {
      errno = fresult2errno(res);
      return -1;
    }
  return f_tell(&file->fil);
}

int _fatfs_mkdir(const char *pathname, mode_t mode)
{
#ifdef ROM
  errno = ENOSYS;
  return -1;
#else
  FRESULT res = f_mkdir(pathname);
  if (res != FR_OK)
    {
      errno = fresult2errno(res);
      return -1;
    }
  return 0;
#endif
}

DIR *_fatfs_opendir(const char *name)
{
#ifdef ROM
  errno = ENOSYS;
  return NULL;
#else
  FRESULT res;
  struct fatfs_dir *ret;
  assert(sizeof(FILINFO) == sizeof(struct dirent));
  ret = calloc(1, sizeof(*ret));
  if (ret == NULL)
    {
      errno = ENOMEM;
      return NULL;
    }
  res = f_opendir(&ret->dir, name);
  if (res != FR_OK)
    {
      free(ret);
      if (res == FR_NO_FILESYSTEM)
        {
          _recoverable_error("No FAT32 filesystem on SD card");
        }
      errno = fresult2errno(res);
      return NULL;
    }
  return &ret->dir;
#endif
}

static ssize_t fatfs_read(struct _file *file, void *buf, size_t count)
{
  FRESULT res;
  unsigned bytes_read = 0;
  res = f_read(&file->fil, buf, count, &bytes_read);
  if (res != FR_OK)
    {
#ifdef ROM
      _rom_fatal_error("fatfs_read", res);
#endif
      errno = fresult2errno(res);
      return -1;
    }
  return bytes_read;
}

struct dirent *_fatfs_readdir(DIR *dirp)
{
#ifdef ROM
  errno = ENOSYS;
  return NULL;
#else
  struct fatfs_dir *d = (struct fatfs_dir *)dirp;
  struct dirent *dirent = &d->dirent;
  if (!d->dotdot_returned) {
    /* FatFs does not return dot entries, so synthesise ".." first. */
    d->dotdot_returned = true;
    strcpy(dirent->d_name, "..");
    dirent->d_attrib = AM_DIR;
    return dirent;
  }
  FRESULT res = f_readdir(&d->dir, (FILINFO *)dirent);
  if (res != FR_OK)
    {
      errno = fresult2errno(res);
      return NULL;
    }
  /* End of the directory: return NULL without changing errno. FatFs keeps
     returning end of directory on later calls. */
  if (dirent->d_name[0] == '\0')
    return NULL;
  return dirent;
#endif
}

int _fatfs_rename (const char *oldpath, const char *newpath)
{
#ifdef ROM
  errno = EROFS;
  return -1;
#else
  FRESULT res;
  res = f_rename(oldpath, newpath);
  if (res != FR_OK)
    {
      errno = fresult2errno(res);
      return -1;
    }
  return 0;
#endif
}

int _fatfs_stat (const char *__restrict filename, struct stat *__restrict buf)
{
#ifdef ROM
  errno = ENOSYS;
  return -1;
#else
  FRESULT res;
  FILINFO info;
  res = f_stat(filename, &info);
  if (res != FR_OK)
    {
      errno = fresult2errno(res);
      return -1;
    }
  buf->st_dev = 0;
  buf->st_ino = 0;
  buf->st_mode = ((info.fattrib & AM_RDO) ? 0444 : 0666) | ((info.fattrib & AM_DIR) ? (S_IFDIR | 0111) : S_IFREG);
  buf->st_nlink = 1;
  buf->st_uid = 0;
  buf->st_gid = 0;
  buf->st_rdev = 0;
  buf->st_size = info.fsize;
  memset(&buf->st_atim, 0, sizeof(buf->st_atim));
  memset(&buf->st_mtim, 0, sizeof(buf->st_mtim));
  memset(&buf->st_ctim, 0, sizeof(buf->st_ctim));
  buf->st_blksize = 0;
  buf->st_blocks = 0;
  return 0;
#endif
}

int _fatfs_unlink(const char *path)
{
#ifdef ROM
  errno = EROFS;
  return -1;
#else
  FRESULT res;
  res = f_unlink(path);
  if (res != FR_OK)
    {
      errno = fresult2errno(res);
      return -1;
    }
  return 0;
#endif
}

static ssize_t fatfs_write(struct _file *file, const void *buf, size_t count)
{
#ifdef ROM
  errno = EROFS;
  return -1;
#else
  FRESULT res;
  unsigned bytes_written = 0;
  if (file->flags & O_APPEND)
    {
      /* POSIX: the offset is set to the end of the file before each write. */
      res = f_lseek(&file->fil, f_size(&file->fil));
      if (res != FR_OK)
        {
          errno = fresult2errno(res);
          return -1;
        }
    }
  res = f_write(&file->fil, buf, count, &bytes_written);
  if (res != FR_OK)
    {
      errno = fresult2errno(res);
      return -1;
    }
  return bytes_written;
#endif
}

static struct _file_ops fatfs_ops = {
    .close = fatfs_close,
    .lseek = fatfs_lseek,
    .read = fatfs_read,
    .write = fatfs_write,
};

int _fatfs_open(struct _file *file, const char *filename, int flags, mode_t mode)
{
  FRESULT res;
  _init_fatfs();
  memset(&file->fil, 0, sizeof(file->fil));
  int accmode = flags & O_ACCMODE;
  int f_mode;
  /* O_TRUNC is applied with f_truncate() after opening rather than with
     FA_CREATE_ALWAYS, because FA_CREATE_ALWAYS also resets the file's
     attributes and creation time, whereas POSIX requires the mode to be
     left unchanged. O_APPEND is applied on each write. */
  if ((flags & (O_CREAT | O_EXCL)) == (O_CREAT | O_EXCL))
    f_mode = FA_CREATE_NEW;
  else if (flags & O_CREAT)
    f_mode = FA_OPEN_ALWAYS;
  else
    f_mode = FA_OPEN_EXISTING;
  if (accmode == O_RDWR)
    f_mode |= FA_READ | FA_WRITE;
  else if (accmode == O_WRONLY)
    f_mode |= FA_WRITE;
  else
    f_mode |= FA_READ;
  res = f_open(&file->fil, filename, f_mode);
  if (res != FR_OK)
    {
      if (!_ignore_sdcard_errors)
        {
          if (res == FR_NO_FILESYSTEM)
            {
              const char *error_message = "No FAT32 filesystem on SD card";
#ifdef ROM
              _fatal_error(error_message);
#else
              _recoverable_error(error_message);
#endif
            }
          else
            {
#ifdef ROM
              if (res != FR_NO_FILE && res != FR_NO_PATH)
                _rom_fatal_error("_fatfs_open", res);
#endif
            }
        }
      errno = fresult2errno(res);
      return -1;
    }
#ifndef ROM
  /* POSIX leaves O_TRUNC with O_RDONLY undefined; ignore it in that case. */
  if ((flags & O_TRUNC) && (f_mode & FA_WRITE))
    {
      res = f_truncate(&file->fil);
      if (res != FR_OK)
        {
          f_close(&file->fil);
          errno = fresult2errno(res);
          return -1;
        }
      /* f_truncate() does nothing to a file that is already empty, but
         POSIX still requires st_mtime and st_ctime to be updated. Set
         FatFs's (private) FA_MODIFIED flag so that f_sync()/f_close()
         update the modification time. */
      file->fil.flag |= FATFS_FA_MODIFIED;
    }
#endif
  file->flags = flags;
  file->ops = &fatfs_ops;
  return 0;
}
