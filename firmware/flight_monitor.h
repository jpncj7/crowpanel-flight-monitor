#include <stdbool.h>
#pragma once
// Start the overhead-flight task (CrowPanel 2.13). Safe to call once at boot;
// it waits for Wi-Fi (provisioned by the gadget pairing flow) before polling.
void flight_monitor_start(void);
bool flight_monitor_set_home(const char *arg);
// Ask for an immediate poll+redraw (e.g. from a future gadget command).
void flight_monitor_refresh_now(void);
