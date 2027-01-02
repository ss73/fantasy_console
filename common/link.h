// The link between the console (Pico 2) and the I/O controller (Pico 2 W): a UART at 3 Mbaud
// carrying framed packets, shared by both firmwares.
//
// A packet is SYNC, type, payload length (0-255), the payload, then a CRC-8 (polynomial 0x07,
// initial value 0) over the type, length and payload. A receiver that loses its place looks for
// the next SYNC; the CRC throws away what it picked up meanwhile.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define LINK_BAUD 3000000
#define LINK_SYNC 0xA5
#define LINK_PAYLOAD_MAX 255

enum {
    LINK_PADS = 0x01,       // I/O -> console: slot 1 and 2 buttons (16 bits each, SNES order, 1 =
                            // pressed), then a byte: bit 0 slot 1 has a pad, bit 1 slot 2
    LINK_KEY = 0x02,        // I/O -> console: HID usage, then flags: bit 0 released
    LINK_MOUSE = 0x03,      // I/O -> console: X and Y movement (signed 16 bits), buttons, wheel
    LINK_FILE = 0x04,       // both ways: bytes of a cart push session (tools/cartpush), as tools/sdput
                            // sends and the console answers over USB serial; towards the console only
                            // as many as it has granted (LINK_CTRL_FILE_MORE)
    LINK_TERM = 0x05,       // both ways: the console's terminal over the network (tools/console): keys
                            // towards the console (only as granted, LINK_CTRL_TERM_MORE), what it
                            // prints back, as its USB serial port carries them
    LINK_NET = 0x06,        // both ways: bytes of the modem's connection (ATDT), each way only as
                            // many as the other side has granted (LINK_CTRL_NET_MORE, LINK_CTRL_NET_ROOM)
    LINK_FW = 0x07,         // console -> I/O: bytes of a firmware image for the I/O controller, read from
                            // the console's card (LINK_CTRL_FW_BEGIN), only as many as granted (LINK_CTRL_FW_MORE)
    LINK_CTRL = 0x10,       // both ways: a subtype byte, then its data
};

enum {
    LINK_CTRL_HELLO = 0x01, // I/O -> console every 500 ms: protocol version, firmware version, then its
                            // build time ("2026-12-30 21:05", FW_STAMP_LEN bytes; from version 11),
                            // then its RP2350 stepping (2 = A2), USB devices gone so far (16 bits),
                            // how many of those its line check took for unplugged (16 bits) and the
                            // longest run of SE0 frames it didn't count
    LINK_CTRL_DEVICES = 0x02, // I/O -> console when it changes and every second: what is connected.
                            // Seconds left of Bluetooth pairing (0: not pairing), then for each
                            // device: its source (the number LINK_CTRL_SLOT takes; 0xFF for a
                            // keyboard or mouse), kind (LINK_DEV_*), slot (0 none, 1, 2), the length
                            // of its name, the name (upper case ASCII, at most LINK_NAME bytes)
    LINK_CTRL_SLOT = 0x03,  // console -> I/O: source, slot (1 or 2): that pad takes the slot, and
                            // the pad that was there takes its old one (or none)
    LINK_CTRL_PAIR = 0x04,  // console -> I/O: seconds to take new Bluetooth pads for (0 stops)
    LINK_CTRL_FORGET = 0x05, // console -> I/O: forget every paired Bluetooth pad
    LINK_CTRL_WIFI = 0x06,  // I/O -> console when it changes and every second: state (LINK_WIFI_*,
                            // ORed with LINK_WIFI_SCANNING and LINK_WIFI_REMOTE), signal (dBm, signed), IP address (4
                            // bytes, 0 when not connected), the length of the network's name, the name
    LINK_CTRL_WIFI_SCAN = 0x07, // console -> I/O: look for networks
    LINK_CTRL_WIFI_NETS = 0x08, // I/O -> console after a scan: for each network, strongest first (at
                            // most LINK_NETS): signal (dBm, signed), 1 if it needs a password, the
                            // length of its name, the name
    LINK_CTRL_WIFI_JOIN = 0x09, // console -> I/O: name length, name, password length, password (empty
                            // for an open network): stored on the I/O controller and joined
    LINK_CTRL_WIFI_FORGET = 0x0A, // console -> I/O: leave the network and forget it
    LINK_CTRL_FILE_OPEN = 0x0B, // I/O -> console: a cart push client connected; its session number
    LINK_CTRL_FILE_CLOSE = 0x0C, // both ways: the session is over (the client went, or the console
                            // ends it)
    LINK_CTRL_FILE_MORE = 0x0D, // console -> I/O: it can take this many more LINK_FILE bytes (16 bits)
    LINK_CTRL_REMOTE = 0x0E, // console -> I/O: 1 allows remote access (cart push, the terminal, the
                            // I/O log: the I/O controller listens), 0 not
    LINK_CTRL_TERM_OPEN = 0x0F, // I/O -> console: a terminal client connected; its session number
    LINK_CTRL_TERM_CLOSE = 0x10, // I/O -> console: it went
    LINK_CTRL_TERM_MORE = 0x11, // console -> I/O: it can take this many more LINK_TERM bytes (16 bits)
    LINK_CTRL_TIME = 0x12,  // I/O -> console every second and when it changes: UTC as milliseconds
                            // since 1970 (64 bits; 0 not known: no time from the network yet), the
                            // time zone (signed, quarter hours east of UTC), the summer time rule
                            // (LINK_DST_*), minutes since the network last gave the time (16 bits,
                            // at most 0xFFFF)
    LINK_CTRL_ZONE = 0x13,  // console -> I/O: time zone, summer time rule, as in LINK_CTRL_TIME:
                            // kept in the I/O controller's flash with the network
    LINK_CTRL_NET_OPEN = 0x14, // console -> I/O: connection number, port (16 bits), the host's name or
                            // address (the rest): hangs up any connection and dials this one
    LINK_CTRL_NET_STATE = 0x15, // I/O -> console when it changes: connection number, LINK_NET_*
    LINK_CTRL_NET_CLOSE = 0x16, // console -> I/O: hang up
    LINK_CTRL_NET_MORE = 0x17, // console -> I/O: it can take this many more LINK_NET bytes (16 bits)
    LINK_CTRL_NET_ROOM = 0x18, // I/O -> console: it can take this many more LINK_NET bytes (16 bits);
                            // the whole of its buffer is granted when the connection is made
    LINK_CTRL_PUSH_STATE = 0x19, // I/O -> console every 500 ms: the cart push client's session number,
                            // the terminal client's (0: none). A lost FILE_OPEN or TERM_OPEN (the
                            // console's receive ring can wrap while it is busy loading a cart) would
                            // otherwise leave the console on the last session, granting nothing
    LINK_CTRL_FW_BEGIN = 0x1A, // console -> I/O: an image for the I/O controller follows as LINK_FW
                            // bytes: its size and CRC-32 (32 bits each). Answered LINK_CTRL_FW_ANSWER
    LINK_CTRL_FW_MORE = 0x1B, // I/O -> console: it can take this many more LINK_FW bytes (16 bits): a
                            // flash sector's worth, each only once the last one is written, as the
                            // controller hears nothing while it writes flash
    LINK_CTRL_FW_ANSWER = 0x1C, // I/O -> console: LINK_FW_*, then a reason (text) for LINK_FW_ERR
    LINK_CTRL_LOG = 0x1D,   // I/O -> console: a line of the USB host's log (text), which the console
                            // prints as "io: ..." (the I/O controller's own USB serial has it too)
    // Grants as totals (from I/O firmware 12): the MORE and ROOM grants above are increments, so one
    // lost packet (a CRC error, or the console's receive ring wrapping while it reads the card) left
    // the two sides disagreeing about what is still on its way for good, and the stream stalled. An
    // UPTO says "send until your running total (16 bits, wrapping, from 0 at the session's or
    // connection's start) reaches this", so a lost one is mended by the next; a SENT, every 200 ms
    // while a stream is open, says what the sender's running total is, and as the UART keeps packets
    // in order, whatever it counts that never came was lost and stops being waited for. The
    // increments still go out beside them for older firmware; a side that has had an UPTO for the
    // session ignores increments.
    LINK_CTRL_FILE_UPTO = 0x1E, // console -> I/O: session, total (16 bits) of LINK_FILE bytes it may send
    LINK_CTRL_TERM_UPTO = 0x1F, // console -> I/O: session, total of LINK_TERM bytes it may send
    LINK_CTRL_NET_UPTO = 0x20,  // console -> I/O: connection number, total of LINK_NET bytes it may send
    LINK_CTRL_ROOM_UPTO = 0x21, // I/O -> console: connection number, total of LINK_NET bytes the console
                                // may send
    LINK_CTRL_SENT = 0x22,  // both ways: stream (LINK_FILE, LINK_TERM or LINK_NET), its session or
                            // connection number, the sender's running total (16 bits)
};

enum { LINK_FW_OK, LINK_FW_DONE, LINK_FW_ERR };       // FW_ANSWER: taken (grants follow), written and checked
                                                       // (it restarts into it), or refused

enum { LINK_WIFI_OFF, LINK_WIFI_CONNECTING, LINK_WIFI_CONNECTED, LINK_WIFI_BAD_PASSWORD,
       LINK_WIFI_NOT_FOUND, LINK_WIFI_FAILED, LINK_WIFI_NO_RADIO };
#define LINK_WIFI_SCANNING 0x80
#define LINK_WIFI_REMOTE 0x40                          // remote access is allowed
#define LINK_NETS 7

enum { LINK_DEV_SNES = 1, LINK_DEV_USB_PAD, LINK_DEV_BT_PAD, LINK_DEV_KEYBOARD, LINK_DEV_MOUSE,
       LINK_DEV_BT_KEYBOARD, LINK_DEV_BT_MOUSE };
#define LINK_NAME 20
#define LINK_DEVICES 10                                // at most this many in LINK_CTRL_DEVICES

enum { LINK_DST_NONE, LINK_DST_EU, LINK_DST_US };
enum { LINK_NET_IDLE, LINK_NET_CONNECTING, LINK_NET_CONNECTED, LINK_NET_CLOSED };   // (CLOSED: failed or ended)   // summer time: none, the EU's, the US's

#define LINK_VERSION 9

static inline uint8_t link_crc8(uint8_t crc, uint8_t b) {
    crc ^= b;
    for (int i = 0; i < 8; i++)
        crc = (uint8_t)(crc & 0x80 ? (crc << 1) ^ 0x07 : crc << 1);
    return crc;
}

// Writes a packet into out (len + 4 bytes); returns its size
static inline int link_encode(uint8_t *out, uint8_t type, const uint8_t *payload, uint8_t len) {
    uint8_t crc = link_crc8(link_crc8(0, type), len);
    out[0] = LINK_SYNC;
    out[1] = type;
    out[2] = len;
    for (int i = 0; i < len; i++) {
        out[3 + i] = payload[i];
        crc = link_crc8(crc, payload[i]);
    }
    out[3 + len] = crc;
    return len + 4;
}

// A receiver: feed it bytes; it returns true when a whole, checked packet is in type, len, data
typedef struct {
    uint8_t state, type, len, pos, crc;
    uint8_t data[LINK_PAYLOAD_MAX];
    uint32_t bad;           // packets dropped for their CRC
} link_rx;

static inline bool link_feed(link_rx *r, uint8_t b) {
    switch (r->state) {
    case 0:                                            // looking for SYNC
        if (b == LINK_SYNC)
            r->state = 1;
        return false;
    case 1:
        r->type = b;
        r->crc = link_crc8(0, b);
        r->state = 2;
        return false;
    case 2:
        r->len = b;
        r->crc = link_crc8(r->crc, b);
        r->pos = 0;
        r->state = b ? 3 : 4;
        return false;
    case 3:
        r->data[r->pos++] = b;
        r->crc = link_crc8(r->crc, b);
        if (r->pos == r->len)
            r->state = 4;
        return false;
    default:                                           // the CRC
        r->state = 0;
        if (b == r->crc)
            return true;
        r->bad++;
        return false;
    }
}
