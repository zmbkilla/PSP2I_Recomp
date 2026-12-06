
#ifndef PSP2I_RATEAUDIT_H
#define PSP2I_RATEAUDIT_H

void rateaudit_init(const char *exe_dir);

void rateaudit_vblank(void);

void rateaudit_start(void);

void rateaudit_start_press(void);

const char *rateaudit_status(void);

#endif
