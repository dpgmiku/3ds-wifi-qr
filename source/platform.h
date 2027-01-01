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
// Signal of the connection in use, 0 (hardly any) to 3 (strong). Only reads
// what the 3DS shows in its own status bar.
int pl_signal(void);
// Switches to one of the three and stays there as long as the app runs. Blocks
// while trying; fills msg with a sentence for the user.
bool pl_connect(int slot, char *msg, size_t cap);
extern uint32_t pl_error; // Nintendo's code for the last failed connection, 0 if it gave none
void pl_disconnect(void); // end our connection and let the 3DS choose by itself
// The 3DS's network service keeps its own copy of the connections and can save
// the one in use over ours. Ends every connection and clears its copy of the
// places in `empty`, so that what we write afterwards is the last word.
void pl_quiet_network(const bool empty[3]);
bool pl_restart(void);
void pl_present(void); // push both screens out now
