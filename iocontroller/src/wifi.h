// Wi-Fi (wifi.c): the CYW43439 as a station on the network chosen in the console's Wi-Fi page.
// The network's name and password live in the I/O controller's flash and never leave it.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "link.h"                                      // (LINK_WIFI_*)

#define WIFI_NETS 7                                    // networks a scan reports, strongest first

typedef struct {
    char ssid[33];
    int8_t rssi;                                       // dBm
    bool secured;
} wifi_net;

void wifi_start(void);                                 // after the radio is up (bt_start): joins the stored network
void wifi_poll(void);                                  // core 0, every millisecond: follows the connection
void wifi_scan(void);                                  // looks for networks; wifi_scanned says when done
bool wifi_scanned(void);                               // a scan finished since the last call
int wifi_networks(wifi_net *out);                      // what the last scan found
void wifi_join(const char *ssid, const char *password);   // stored, then joined
void wifi_forget(void);                                // leaves and forgets the network
// Remote access (push.c): off unless turned on in the console's Wi-Fi page; kept in flash with the network
bool wifi_push(void);
void wifi_set_push(bool on);
// The time zone (LINK_CTRL_ZONE), kept with the network: quarter hours east of UTC, LINK_DST_*
void wifi_zone(int8_t *zone, uint8_t *dst);
void wifi_set_zone(int8_t zone, uint8_t dst);          // kept 2 s after the last change
// The link's LINK_CTRL_WIFI payload (after the subtype): state, signal, IP, the network's name
int wifi_status(uint8_t *p);
void wifi_describe(char *buf, int size);
void wifi_history(char *buf, int size);              // the join's last state changes, timed from start-up               // one line for the serial console
