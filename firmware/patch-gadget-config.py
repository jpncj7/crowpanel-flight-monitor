#!/usr/bin/env python3
"""Patch SDK app.c so display.draw_url can also set flight-monitor home.

The Muse gadget command set is fixed (no custom commands), but draw_url
takes a URL — so encode config in the query string:

    display.draw_url  url="https://example.com/image.jpg?home=0.0,0.0"

(Replace 0.0,0.0 with the real latitude,longitude.) The image still
draws; the coordinates are queued for the flight task, which saves them
to NVS and re-polls immediately. Only a real query parameter matches
(?home= or &home=), never "home=" elsewhere in the URL. Idempotent, and
upgrades the earlier loose-match hook in place.
"""
import pathlib, sys

candidates = [pathlib.Path.home() / "muse-gadget-sdk/esp32/main/app.c",
              pathlib.Path("esp32/main/app.c"), pathlib.Path("main/app.c")]
path = next((p for p in candidates if p.exists()), None)
if not path:
    sys.exit("app.c not found — run from the SDK root or ~/muse-gadget-sdk")
t = path.read_text()
if '"?home="' in t:
    print("already patched:", path); raise SystemExit

hook_body = '''
        /* Flight-monitor config via draw_url query: ?home=lat,lon */
        if (!draw_file) {
            cJSON *u = cJSON_GetObjectItem(params, "url");
            const char *url = (cJSON_IsString(u) && u->valuestring)
                                  ? u->valuestring : NULL;
            const char *q = NULL;
            if (url) {
                const char *a = strstr(url, "?home=");
                const char *b = strstr(url, "&home=");
                q = (a && b) ? (a < b ? a : b) : (a ? a : b);
            }
            if (q) {
                extern bool flight_monitor_set_home(const char *arg);
                flight_monitor_set_home(q + 6);
            }
        }'''

# Upgrade the earlier loose-match hook if it is already installed.
old_hook_body = '''
        /* Flight-monitor config via draw_url query: ?home=lat,lon */
        if (!draw_file) {
            cJSON *u = cJSON_GetObjectItem(params, "url");
            const char *q = (cJSON_IsString(u) && u->valuestring)
                                ? strstr(u->valuestring, "home=") : NULL;
            if (q) {
                extern bool flight_monitor_set_home(const char *arg);
                flight_monitor_set_home(q + 5);
            }
        }'''
if old_hook_body in t:
    path.write_text(t.replace(old_hook_body, hook_body, 1))
    print("upgraded loose-match hook:", path)
    raise SystemExit

anchor = '    if (draw_file || gray_levels || strcmp(command, "display.draw_url") == 0) {'
assert anchor in t, "draw_url anchor not found — SDK layout changed"
path.write_text(t.replace(anchor, anchor + hook_body, 1))
print("patched:", path)
