#ifndef PSP2I_PROD_H
#define PSP2I_PROD_H

#include <stddef.h>

int prod_check(const char *dir, char *root, size_t root_cap, char *eboot, size_t eboot_cap,
               char *iso, size_t iso_cap);

#endif
