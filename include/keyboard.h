#ifndef KEYBOARD_H
#define KEYBOARD_H

void keyboard_init(void);
void keyboard_handler(void);
/* Sleeps until a key arrives. Must be called with interrupts enabled. */
char keyboard_getchar(void);
/* Returns 1 and stores a key, or 0 when none is queued. */
int keyboard_try_getchar(char *out);

#endif
