#!/usr/bin/env python3
"""A fake wpa_supplicant control socket: answers PING, SCAN and SCAN_RESULTS like the real one (the first
SCAN_RESULTS after a SCAN has the header only, as when the scan has not finished)."""
import os, socket, sys
d = sys.argv[1]
os.makedirs(d, exist_ok=True)
path = os.path.join(d, "wlan0")
if os.path.exists(path):
    os.unlink(path)
s = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)
s.bind(path)
HEADER = "bssid / frequency / signal level / flags / ssid\n"
ROWS = (
    "aa:aa:aa:aa:aa:01\t2412\t-50\t[WPA2-PSK-CCMP][ESS]\tHome\n"
    "aa:aa:aa:aa:aa:02\t2437\t-80\t[WPA2-PSK-CCMP][ESS]\tHome\n"
    "aa:aa:aa:aa:aa:03\t2462\t-70\t[ESS]\tCafe Free\n"
    "aa:aa:aa:aa:aa:04\t2412\t-60\t[WPA2-EAP-CCMP][ESS]\tCorp\n"
    "aa:aa:aa:aa:aa:05\t2412\t-40\t[WPA2-PSK-CCMP][ESS]\t\n"
    "aa:aa:aa:aa:aa:06\t2412\t-45\t[WEP][ESS]\tOld\n"
    "aa:aa:aa:aa:aa:07\t2412\t-65\t[WPA2-PSK-CCMP+SAE-CCMP][ESS]\tCaf\\xc3\\xa9\n"
)
polls = 0
open(os.path.join(d, "ready"), "w").close()
while True:
    data, addr = s.recvfrom(4096)
    cmd = data.decode().strip()
    if cmd == "PING":
        r = "PONG\n"
    elif cmd == "SCAN":
        polls = 0
        r = "OK\n"
    elif cmd == "STATUS":
        r = "bssid=aa:aa:aa:aa:aa:01\nssid=Home\nwpa_state=COMPLETED\nip_address=192.168.1.20\n"
    elif cmd == "SCAN_RESULTS":
        polls += 1
        r = HEADER + (ROWS if polls >= 2 else "")
    else:
        r = "UNKNOWN COMMAND\n"
    if addr:
        s.sendto(r.encode(), addr)
