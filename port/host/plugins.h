#ifndef PSP2I_PLUGINS_H
#define PSP2I_PLUGINS_H
#include <stddef.h>
#include <stdint.h>

void plugins_load(const char *game_dir, const char *build_name);
void plugins_after_boot(void);
void plugins_vblank(void);
void plugins_shutdown(void);

#define PLUGIN_NAME_LEN 32
#define PLUGIN_VER_LEN  16
typedef struct {
    char    name[PLUGIN_NAME_LEN];
    char    version[PLUGIN_VER_LEN];
    uint8_t sha256[32];
} plugin_id;
int  plugins_list(plugin_id *out, int max);

int  plugins_restrict(const plugin_id *allowed, int n);

void        plugins_set_off(const char *files);
void        plugins_off_list(char *out, size_t n);
int         plugins_count(void);
const char *plugins_label(int i);
int         plugins_enabled(int i);
void        plugins_enable(int i, int on);

void plugins_input(uint32_t held);

int  plugins_ask_next(int *who, const char **title, const char **o1, const char **d1, const char **o2, const char **d2);
void plugins_ask_answer(int who, int answer);
int  plugins_overlay_line(int k, const char **text, uint32_t *rgb);
int  plugins_option(const char *name);
#endif
