
#ifndef PSP2I_LOGFILE_H
#define PSP2I_LOGFILE_H

#include <stddef.h>
#include <stdio.h>

FILE *log_open_rotated(const char *path);
void log_path(char *out, size_t cap, const char *base, const char *name);

#endif
