#ifndef _UNISTD_H
#define _UNISTD_H
#include <stddef.h>
typedef int ssize_t;
typedef long off_t;
#ifndef SEEK_SET
#define SEEK_SET 0
#define SEEK_CUR 1
#define SEEK_END 2
#endif
ssize_t read(int fd, void *buf, size_t count);
ssize_t write(int fd, const void *buf, size_t count);
int close(int fd);
void _exit(int status);
off_t lseek(int fd, off_t offset, int whence);
int unlink(const char *path);
int remove(const char *path);
int rename(const char *oldpath, const char *newpath);
int access(const char *path, int mode);
int isatty(int fd);
int mkdir(const char *path, int mode);
int rmdir(const char *path);
char *getcwd(char *buf, size_t size);
#endif
