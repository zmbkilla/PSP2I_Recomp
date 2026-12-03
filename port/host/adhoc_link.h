/* Ad hoc play's link on Windows: one TCP connection per player, with a Host /
 * Join window when a session starts. See adhoc_link.c and port/ADHOC.md. */
#ifndef PSP2I_ADHOC_LINK_H
#define PSP2I_ADHOC_LINK_H

#include <psprecomp/adhoc.h>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <windows.h>

/* The link for psp_adhoc_set_link. owner: the game window (the Host / Join
 * window is centred on it); addr / port / nick: the last address, the port
 * and this player's nickname; save is called with the address and port the
 * player chose; log gets a line per session event. NULL if sockets are
 * unavailable. */
const psp_adhoc_link *adhoc_link_init(HWND owner, const char *addr, int port, const char *nick,
                                      void (*save)(const char *addr, int port), void (*log)(const char *fmt, ...));

/* The controller's buttons (PSP bits), from the main thread's poll each
 * vblank, for the Host / Join window. Returns 1 while that window is open:
 * the game then gets no buttons. */
int adhoc_link_pad(uint32_t buttons);

/* The ad hoc prompt in the game window (join_prompt.h) instead of the Host /
 * Join window: on, hosting or joining posts a request --
 * adhoc_link_prompt_wanted gives it once: hosting or not, the last address
 * and port -- and waits for adhoc_link_prompt_answer (ok with the address
 * and port, or cancelled; a host's password: the room's, "" or NULL none). */
void adhoc_link_use_prompt(int on);
int  adhoc_link_prompt_wanted(int *host, char *addr, size_t cap, int *port);
void adhoc_link_prompt_answer(int ok, const char *addr, int port, const char *password);

/* A joiner whose host's room has a password, when its game picks that room
 * (adhoc_link_join_gate, for psp_adhoc_set_join_gate):
 * adhoc_link_password_wanted gives the request once (wrong: the last answer
 * was refused) and the JOIN waits for adhoc_link_password_answer (ok with the
 * password, or cancelled: the game is turned down). */
int  adhoc_link_join_gate(const uint8_t host[6]);
int  adhoc_link_password_wanted(int *wrong);

/* A joiner whose host runs plugins, when its game picks that room (before
 * the password, if any): adhoc_link_plugins_wanted gives the host's list
 * once (one "NAME VERSION" line each, upper case; returns the count) and the
 * JOIN waits for adhoc_link_plugins_answer (ok: join; else the game is
 * turned down). No plugins on the host: nothing is asked. */
int  adhoc_link_plugins_wanted(char lines[][48], int max);
void adhoc_link_plugins_answer(int ok);
void adhoc_link_password_answer(int ok, const char *password);

#endif
