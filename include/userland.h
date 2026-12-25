#ifndef USERLAND_H
#define USERLAND_H

/*
 * Choose the root filesystem: a SimpleFS disk partition when there is a valid
 * one, otherwise an empty ramdisk. Returns 0 when neither can be mounted.
 */
int root_mount(void);
int root_is_persistent(void);

/* Start /init and never return. Returns only if /init cannot be loaded. */
void userland_start(void);

#endif
