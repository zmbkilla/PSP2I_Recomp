#ifndef PSP2I_PLUGINS_H
#define PSP2I_PLUGINS_H
#include <stddef.h>
#include <stdint.h>
/* Plugins (plugins.c; the interface is psp2i_plugin.h): every shared library
 * in <game_dir>/plugins, loaded once at start after the port's own hooks. */
void plugins_load(const char *game_dir, const char *build_name);
void plugins_after_boot(void);        /* the game booted again: firmware overrides back in place */
void plugins_vblank(void);
void plugins_shutdown(void);

/* A loaded plugin as other players see it: its name and version (from its
 * init) and the SHA-256 of its file, which is what identifies it. */
#define PLUGIN_NAME_LEN 32
#define PLUGIN_VER_LEN  16
typedef struct {
    char    name[PLUGIN_NAME_LEN];
    char    version[PLUGIN_VER_LEN];
    uint8_t sha256[32];
} plugin_id;
int  plugins_list(plugin_id *out, int max);       /* the loaded ones switched on; returns the count (out NULL: just the count) */

/* Only the plugins whose file matches one in `allowed` (by SHA-256) run; the
 * others pass every call on untouched and get no frame callbacks. n < 0:
 * all run again. Returns how many stay on. */
int  plugins_restrict(const plugin_id *allowed, int n);

/* The menu's PLUGINS page. A plugin switched off stays loaded but passes
 * every call on untouched and gets no frame callbacks. The files switched
 * off are kept in the settings as "a.dll|b.dll" (plugins_set_off before
 * plugins_load; plugins_off_list after a change). */
void        plugins_set_off(const char *files);
void        plugins_off_list(char *out, size_t n);
int         plugins_count(void);                  /* loaded plugins, in load order */
const char *plugins_label(int i);                 /* its name */
int         plugins_enabled(int i);
void        plugins_enable(int i, int on);
#endif
