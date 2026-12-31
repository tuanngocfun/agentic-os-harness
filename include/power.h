#ifndef POWER_H
#define POWER_H

enum power_action { POWER_RESTART, POWER_OFF };

/* Returns only on a failed disk flush. The caller can report it and retry. */
void power_shutdown(enum power_action action);

#endif
