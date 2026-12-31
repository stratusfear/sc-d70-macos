#include "Packets.h"
#include <string.h>

void EncoderReset(Encoder *e) { memset(e, 0, sizeof *e); }

static size_t Emit(uint8_t cable, uint8_t code, const uint8_t *midi, size_t count, uint8_t *usb) {
    memset(usb, 0, 4);
    usb[0] = (uint8_t)(cable << 4 | code);
    memcpy(usb + 1, midi, count);
    return 4;
}

// The size of a message that starts with this status, and its packet code.
// 0 for undefined ones.
static size_t MessageSize(uint8_t status, uint8_t *code) {
    *code = status >> 4;
    if (status < 0xF0) return (status & 0xE0) == 0xC0 ? 2 : 3;
    switch (status) {
    case 0xF1:
    case 0xF3: *code = 0x2; return 2;
    case 0xF2: *code = 0x3; return 3;
    case 0xF6: *code = 0x5; return 1;
    default: return 0;
    }
}

size_t EncoderEncode(Encoder *e, uint8_t cable, const uint8_t *midi, size_t count, uint8_t *usb) {
    size_t size = 0;
    for (size_t i = 0; i < count; i++) {
        const uint8_t byte = midi[i];
        if (byte >= 0xF8) {  // Real-time: allowed anywhere, even inside other messages.
            size += Emit(cable, 0xF, &byte, 1, usb + size);
            continue;
        }
        if (byte == 0xF7) {
            if (e->inSysEx) {
                e->pending[e->count++] = byte;
                size += Emit(cable, (uint8_t)(0x4 + e->count), e->pending, e->count, usb + size);
            }
            EncoderReset(e);
            continue;
        }
        if (byte >= 0x80) {
            e->inSysEx = byte == 0xF0;
            e->count   = 0;
        } else if (!e->inSysEx && e->count == 0) {
            continue;  // Data that belongs to nothing.
        }
        e->pending[e->count++] = byte;

        uint8_t code      = 0x4;
        const size_t full = e->inSysEx ? 3 : MessageSize(e->pending[0], &code);
        if (full == 0) {
            EncoderReset(e);
        } else if (e->count == full) {
            size += Emit(cable, code, e->pending, full, usb + size);
            e->count = 0;
        }
    }
    return size;
}

size_t PacketDecode(const uint8_t usb[4], uint8_t *cable, uint8_t midi[3]) {
    // MIDI bytes for each code (USB-MIDI 1.0, table 4-1).
    static const uint8_t sizes[16] = {0, 0, 2, 3, 3, 1, 2, 3, 3, 3, 3, 3, 2, 2, 3, 1};
    *cable                         = usb[0] >> 4;
    memcpy(midi, usb + 1, 3);
    return sizes[usb[0] & 0x0F];
}
