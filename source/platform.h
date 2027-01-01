// Everything that touches the console. platform_3ds.c is the real one,
// tests/host.c a simulated one for a PC.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __3DS__
#define SD_ROOT "sdmc:/3ds"
#else
#define SD_ROOT "testsd/3ds"
#endif

bool pl_slot_read(int slot, void *out);
bool pl_slot_write(int slot, const void *in);
bool pl_commit(void);

typedef enum { KB_TEXT, KB_IP, KB_NUMBER } kb_kind;
bool pl_keyboard(kb_kind kind, const char *hint, char *buf, size_t cap); // false = cancelled

// Which of the three the 3DS is connected through right now, or -1.
int pl_active_slot(void);
// Blocks while trying; fills msg with a sentence for the user.
bool pl_test_connection(int slot, char *msg, size_t cap);
bool pl_restart(void);
void pl_present(void); // push both screens out now
