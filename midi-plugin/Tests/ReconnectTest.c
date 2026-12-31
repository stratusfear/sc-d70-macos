// Connects to the real unit again and again, and checks that the first question of
// each connection is answered. USB numbers packets 0, 1, 0, 1 on both sides; if a
// connection ends with the two sides out of step, the next first message is lost.
// Needs the unit, and nothing else connected to it: no plug-in, no bridge. Silent.
#include "Check.h"
#include "../Driver/USB.h"
#include "../Sources/Link.h"
#include "../Sources/Unit.h"
#include <stdatomic.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static atomic_int gReceived;
static atomic_bool gConnected;

static void Received(void *context, int cable, const uint8_t *midi, size_t count) {
    (void)context, (void)cable, (void)midi;
    gReceived += (int)count;
}
static void Active(void *context) { (void)context; }
static void Log(void *context, const char *text) {
    (void)context;
    if (strcmp(text, "connected") == 0)
        gConnected = true;
    else
        printf("%s\n", text);
}

static bool Answered(Link *l) {
    static const uint8_t who[] = {0xF0, 0x7E, 0x7F, 0x06, 0x01, 0xF7};
    gReceived                  = 0;
    LinkSend(l, 0, who, sizeof who);
    for (int ms = 0; gReceived < 15 && ms < 500; ms++)
        usleep(1000);
    return gReceived == 15;
}

int main(void) {
    USB usb = USBCreate(Log);
    Link *l = LinkCreate(
        usb, (LinkEvents){Received, Active, Log, NULL},
        (LinkSetup){.cables = kCables, .hold = 3, .retryHolding = 0.05, .retry = 0.5, .drain = 5});
    // Bring both sides into step, whatever came before.
    for (int i = 0; i < 44; i++) {
        gConnected = false;
        LinkStart(l);
        for (int ms = 0; !gConnected && ms < 3000; ms++)
            usleep(1000);
        if (!gConnected) {
            printf("the unit is off, or something else is connected to it\n");
            return 1;
        }
        const bool first = Answered(l);
        if (i < 4)
            Answered(l);
        else
            CHECK(first);
        // Packets without an answer, so that every mix of odd and even occurs.
        static const uint8_t nothing[] = {0xF0, 0x7D, 0xF7};
        for (int n = 0; n < i % 2; n++)
            LinkSend(l, 0, nothing, sizeof nothing);
        if (i % 4 >= 2) Answered(l);
        LinkStop(l);
    }
    LinkDestroy(l);
    USBDestroy(usb);
    return Report("reconnect");
}
