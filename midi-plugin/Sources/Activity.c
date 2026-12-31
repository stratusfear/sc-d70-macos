#include "Activity.h"

bool ActivityIn(const uint8_t *midi, size_t count) {
    for (size_t i = 0; i < count; i++)
        if (midi[i] != 0xF8 && midi[i] != 0xFE) return true;
    return false;
}

void ActivityMark(Activity *a) { a->marked = true; }

double ActivityWait(const Activity *a, double now) {
    if (!a->marked) return -1;
    const double wait = a->posted + 1 - now;
    return a->everPosted && wait > 0 ? wait : 0;
}

void ActivityPosted(Activity *a, double now) { *a = (Activity){.everPosted = true, .posted = now}; }
