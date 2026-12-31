#ifndef _DIRENT_H
#define _DIRENT_H
typedef struct __dirstream DIR;
struct dirent {
    char d_name[256];
    unsigned char d_type;
    unsigned int d_size;
};
#define DT_UNKNOWN 0
#define DT_DIR 4
#define DT_REG 8
DIR *opendir(const char *name);
struct dirent *readdir(DIR *dirp);
int closedir(DIR *dirp);
#endif
