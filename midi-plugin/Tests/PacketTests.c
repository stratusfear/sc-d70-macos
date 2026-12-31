#include "../Sources/Packets.h"
#include "Check.h"
#include <stdlib.h>
#include <string.h>

#define BYTES(...) (const uint8_t[]){__VA_ARGS__}, sizeof((const uint8_t[]){__VA_ARGS__})

static Encoder gEncoder;
static uint8_t gOut[4096];
static size_t gSize;

static void Begin(void) {
    EncoderReset(&gEncoder);
    gSize = 0;
}
static void Add(uint8_t cable, const uint8_t *midi, size_t count) {
    gSize += EncoderEncode(&gEncoder, cable, midi, count, gOut + gSize);
}
static bool Is(const uint8_t *want, size_t count) {
    return gSize == count && memcmp(gOut, want, count) == 0;
}

static void TestEncoder(void) {
    Begin();  // Channel messages become one packet each.
    Add(2, BYTES(0x90, 60, 100, 0xC1, 5));
    CHECK(Is(BYTES(0x29, 0x90, 60, 100, 0x2C, 0xC1, 5, 0)));

    Begin();  // System common messages have codes by length.
    Add(0, BYTES(0xF3, 7, 0xF2, 1, 2, 0xF6));
    CHECK(Is(BYTES(0x02, 0xF3, 7, 0, 0x03, 0xF2, 1, 2, 0x05, 0xF6, 0, 0)));

    // The code that ends a system-exclusive message depends on what is left.
    Begin();
    Add(2, BYTES(0xF0, 1, 0xF7));
    CHECK(Is(BYTES(0x27, 0xF0, 1, 0xF7)));
    Begin();
    Add(2, BYTES(0xF0, 1, 2, 0xF7));
    CHECK(Is(BYTES(0x24, 0xF0, 1, 2, 0x25, 0xF7, 0, 0)));
    Begin();
    Add(2, BYTES(0xF0, 0xF7));
    CHECK(Is(BYTES(0x26, 0xF0, 0xF7, 0)));

    Begin();  // It continues across calls.
    Add(2, BYTES(0xF0, 1));
    Add(2, BYTES(2, 3));
    Add(2, BYTES(0xF7));
    CHECK(Is(BYTES(0x24, 0xF0, 1, 2, 0x26, 3, 0xF7, 0)));

    Begin();  // A real-time byte inside does not break it.
    Add(2, BYTES(0xF0, 1, 0xF8, 2, 0xF7));
    CHECK(Is(BYTES(0x2F, 0xF8, 0, 0, 0x24, 0xF0, 1, 2, 0x25, 0xF7, 0, 0)));

    Begin();  // Nor a channel message.
    Add(0, BYTES(0x90, 60, 0xFE, 100));
    CHECK(Is(BYTES(0x0F, 0xFE, 0, 0, 0x09, 0x90, 60, 100)));

    Begin();  // A new status abandons it; what follows without status is dropped.
    Add(2, BYTES(0xF0, 1, 0x80, 60, 64, 9, 0xF7));
    CHECK(Is(BYTES(0x28, 0x80, 60, 64)));

    Begin();  // Undefined messages and stray data are dropped.
    Add(0, BYTES(1, 2, 3, 0xF7, 0xF4, 1, 0xF5));
    CHECK(gSize == 0);

    Begin();  // After a reset the rest of a cut message is dropped.
    Add(0, BYTES(0xF0, 1, 2));
    gSize = 0;
    EncoderReset(&gEncoder);
    Add(0, BYTES(3, 4, 0xF7, 0xC0, 7));
    CHECK(Is(BYTES(0x0C, 0xC0, 7, 0)));
}

static void TestDecoder(void) {
    uint8_t cable = 9, midi[3];
    CHECK(PacketDecode((const uint8_t[]){0x29, 0x90, 60, 100}, &cable, midi) == 3);
    CHECK(cable == 2 && midi[0] == 0x90 && midi[1] == 60 && midi[2] == 100);
    static const int lengths[16] = {0, 0, 2, 3, 3, 1, 2, 3, 3, 3, 3, 3, 2, 2, 3, 1};
    for (int code = 0; code < 16; code++)
        CHECK(PacketDecode((uint8_t[]){(uint8_t)(0x10 | code), 1, 2, 3}, &cable, midi) ==
              (size_t)lengths[code]);
    CHECK(PacketDecode((uint8_t[]){0, 0, 0, 0}, &cable, midi) == 0);
}

// Whatever the pieces, the result is the same, stays in its bounds, and
// decodes to whole messages.
static void TestRandom(void) {
    srandom(70);
    for (int round = 0; round < 200000; round++) {
        uint8_t midi[48], *whole = malloc(4 * 48 + 4), *pieces = malloc(4 * 48 + 4);
        const size_t count = (size_t)random() % 49;
        for (size_t i = 0; i < count; i++) {
            const long kind = random() % 8;
            midi[i]         = kind == 0   ? 0xF0
                              : kind == 1 ? 0xF7
                              : kind == 2 ? (uint8_t)(0xF8 + random() % 8)
                              : kind == 3 ? (uint8_t)(0x80 + random() % 128)
                                          : (uint8_t)(random() % 128);
        }
        Encoder a, b;
        EncoderReset(&a);
        EncoderReset(&b);
        const size_t size = EncoderEncode(&a, 1, midi, count, whole);
        size_t got        = 0;
        for (size_t at = 0; at < count;) {
            size_t n = 1 + (size_t)random() % 5;
            if (n > count - at) n = count - at;
            got += EncoderEncode(&b, 1, midi + at, n, pieces + got);
            at += n;
        }
        bool ok = got == size && memcmp(whole, pieces, size) == 0 && size % 4 == 0;
        for (size_t i = 0; ok && i < size; i += 4) {
            uint8_t cable, out[3];
            const size_t n = PacketDecode(whole + i, &cable, out);
            ok             = n > 0 && cable == 1;
            for (size_t k = n; ok && k < 3; k++)
                ok = whole[i + 1 + k] == 0;
        }
        if (!ok || round == 0) CHECK(ok);
        free(whole);
        free(pieces);
    }
}

int main(void) {
    TestEncoder();
    TestDecoder();
    TestRandom();
    return Report("packets");
}
