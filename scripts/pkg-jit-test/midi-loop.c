#include <CoreMIDI/CoreMIDI.h>
#include <stdio.h>
static MIDIEndpointRef source;

static void sendBack(const MIDIPacketList *events, void *ref, void *connection) {
    MIDIReceived(source, events);
}

int main(int argc, char **argv) {
    MIDIClientRef client;
    MIDIEndpointRef dest;
    if (argc != 2) return 1;
    CFStringRef name = CFStringCreateWithCString(NULL, argv[1], kCFStringEncodingUTF8);
    if (MIDIClientCreate(name, NULL, NULL, &client) ||
        MIDISourceCreate(client, name, &source) ||
        MIDIDestinationCreate(client, name, sendBack, NULL, &dest)) return 2;
    CFRelease(name);
    puts("ready");
    fflush(stdout);
    /* The parent closes the pipe when the last VM exits. */
    getchar();
    MIDIEndpointDispose(dest);
    MIDIEndpointDispose(source);
    MIDIClientDispose(client);
    return 0;
}
