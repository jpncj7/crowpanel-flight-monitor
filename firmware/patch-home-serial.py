#!/usr/bin/env python3
"""Add >home=lat,lon serial command hook to sdk_token_console.c (idempotent)."""
import pathlib, sys
p = pathlib.Path.home() / "muse-gadget-sdk/esp32/main/sdk_token_console.c"
t = p.read_text()
if "flight_monitor_set_home" in t:
    print("already patched"); sys.exit(0)
t = t.replace('#include "sdk_token_console.h"',
              '#include "sdk_token_console.h"\n#include "flight_monitor.h"', 1)
t = t.replace("    if (proxy_command(line)) return true;",
              '    if (!strncmp(line, "home=", 5)) return flight_monitor_set_home(line + 5);\n'
              "    if (proxy_command(line)) return true;", 1)
p.write_text(t)
print("patched", "flight_monitor_set_home" in p.read_text())
