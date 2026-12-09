#pragma once

#include <stddef.h>
#include <stdint.h>

#define RETRO_VFS_FILE_ACCESS_READ            (1 << 0)
#define RETRO_VFS_FILE_ACCESS_WRITE           (1 << 1)
#define RETRO_VFS_FILE_ACCESS_READ_WRITE      (RETRO_VFS_FILE_ACCESS_READ | RETRO_VFS_FILE_ACCESS_WRITE)
#define RETRO_VFS_FILE_ACCESS_UPDATE_EXISTING (1 << 2)

#define RETRO_VFS_SEEK_POSITION_START         0
#define RETRO_VFS_SEEK_POSITION_CURRENT       1
#define RETRO_VFS_SEEK_POSITION_END           2

typedef struct RFILE RFILE;

static inline RFILE* filestream_open(const char *path, unsigned mode, unsigned hints)
{
   (void)path; (void)mode; (void)hints;
   return NULL;
}

static inline int filestream_close(RFILE *stream)
{
   (void)stream;
   return 0;
}

static inline int64_t filestream_read(RFILE *stream, void *s, int64_t len)
{
   (void)stream; (void)s; (void)len;
   return 0;
}

static inline int64_t filestream_write(RFILE *stream, const void *s, int64_t len)
{
   (void)stream; (void)s; (void)len;
   return 0;
}

static inline int64_t filestream_seek(RFILE *stream, int64_t offset, int seek_position)
{
   (void)stream; (void)offset; (void)seek_position;
   return -1;
}

static inline int64_t filestream_tell(RFILE *stream)
{
   (void)stream;
   return -1;
}

static inline int64_t filestream_get_size(RFILE *stream)
{
   (void)stream;
   return 0;
}

static inline int filestream_eof(RFILE *stream)
{
   (void)stream;
   return 1;
}

static inline int filestream_flush(RFILE *stream)
{
   (void)stream;
   return 0;
}

static inline char* filestream_gets(RFILE *stream, char *s, size_t len)
{
   (void)stream; (void)s; (void)len;
   return NULL;
}
