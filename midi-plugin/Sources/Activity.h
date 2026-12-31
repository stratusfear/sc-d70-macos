// Decides when to announce that MIDI is flowing. Times are in seconds.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// False for timing clock and active sensing alone, which some devices send
// all the time.
bool ActivityIn(const uint8_t *midi, size_t count);

typedef struct {
    bool marked, everPosted;
    double posted;
} Activity;

void ActivityMark(Activity *a);

// Seconds until an announcement is due; negative when there is none to make.
// The first is due at once, later ones a second apart.
double ActivityWait(const Activity *a, double now);

void ActivityPosted(Activity *a, double now);
