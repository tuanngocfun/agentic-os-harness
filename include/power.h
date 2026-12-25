#ifndef POWER_H
#define POWER_H

/* Flush disks, then reset or switch off the machine. Neither returns. */
__attribute__((noreturn)) void power_restart(void);
__attribute__((noreturn)) void power_off(void);

#endif
