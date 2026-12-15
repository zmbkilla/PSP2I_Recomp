
#ifndef PSP2I_ADHOC_LINK_H
#define PSP2I_ADHOC_LINK_H

#include <psprecomp/adhoc.h>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <windows.h>

const psp_adhoc_link *adhoc_link_init(HWND owner, const char *addr, int port, const char *nick,
                                      void (*save)(const char *addr, int port), void (*log)(const char *fmt, ...));

int adhoc_link_pad(uint32_t buttons);

void adhoc_link_use_prompt(int on);
int  adhoc_link_prompt_wanted(int *host, char *addr, size_t cap, int *port);
void adhoc_link_prompt_answer(int ok, const char *addr, int port, const char *password);

int  adhoc_link_join_gate(const uint8_t host[6]);
int  adhoc_link_password_wanted(int *wrong);

int  adhoc_link_plugins_wanted(char lines[][48], int max);
void adhoc_link_plugins_answer(int ok);
void adhoc_link_password_answer(int ok, const char *password);

int  adhoc_link_players(int *ids, int max, int *self);
int  adhoc_link_plugin_send(int to, const char *plugin, const void *data, uint32_t len);
int  adhoc_link_plugin_recv(int *from, char plugin[32], void **data, uint32_t *len);
const void *adhoc_link_plugin_bytes(void *data);
void adhoc_link_plugin_done(void *data);

#endif
