#ifndef _ANNETTE_TCC_BUILTIN_HEADERS_H
#define _ANNETTE_TCC_BUILTIN_HEADERS_H

typedef struct {
    const char *name;
    const char *data;
    unsigned int size;
} BuiltinHeader;

extern const BuiltinHeader tcc_builtin_headers[];
extern const unsigned int tcc_builtin_header_count;

#endif
