// USB-MIDI 1.0 event packets: four bytes, the first holding the cable number
// and a code for the kind of data, then up to three MIDI bytes.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// One cable's outgoing MIDI. A message may arrive in pieces, so it keeps state.
typedef struct {
    uint8_t pending[3];
    uint8_t count;
    bool inSysEx;
} Encoder;

// Forgets an unfinished message.
void EncoderReset(Encoder *e);

// Writes packets for the MIDI bytes and returns their size. usb needs room for
// 4 * count + 4 bytes. CoreMIDI does not allow running status, nor does this.
size_t EncoderEncode(Encoder *e, uint8_t cable, const uint8_t *midi, size_t count, uint8_t *usb);

// Returns how many MIDI bytes the packet holds; 0 means ignore it.
size_t PacketDecode(const uint8_t usb[4], uint8_t *cable, uint8_t midi[3]);
