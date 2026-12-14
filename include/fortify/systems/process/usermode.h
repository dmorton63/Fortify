#ifndef FORTIFY_USERMODE_H
#define FORTIFY_USERMODE_H

#include <stdbool.h>
#include <stdint.h>

bool usermode_init(void);
bool usermode_enter_smoke(void);
bool usermode_ready(void);
uint64_t usermode_smoke_exit_code(void);

#endif
