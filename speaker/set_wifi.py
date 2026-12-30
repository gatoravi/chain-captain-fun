#!/usr/bin/env python3
"""Tell a Chain Captain which Wi-Fi network to join (for its Speaker tile), over USB.

    python3 speaker/set_wifi.py [PORT]

Open the Speaker tile on the Captain first and plug it in. The script suggests the network this computer is on,
asks for the password without echoing it, and sends "WIFI <ssid><TAB><password>" over the USB serial port. The
Captain joins and saves the network in its own NVS storage; nothing is written on this computer.
PORT defaults to the first /dev/cu.usbmodem* (macOS) or /dev/ttyACM0 (Linux). Uses only the Python standard library.
"""
import getpass, glob, os, select, subprocess, sys, termios, time

def current_ssid():
    try:
        if sys.platform == "darwin":
            out = subprocess.run(["networksetup", "-getairportnetwork", "en0"], capture_output=True, text=True).stdout
            return out.split(": ", 1)[1].strip() if ": " in out else ""
        out = subprocess.run(["nmcli", "-t", "-f", "active,ssid", "dev", "wifi"], capture_output=True, text=True).stdout
        return next((l.split(":", 1)[1] for l in out.splitlines() if l.startswith("yes:")), "")
    except (OSError, IndexError):
        return ""

def main():
    port = sys.argv[1] if len(sys.argv) > 1 else (sorted(glob.glob("/dev/cu.usbmodem*")) or ["/dev/ttyACM0"])[0]
    guess = current_ssid()
    ssid = input(f"Wi-Fi network [{guess}]: ").strip() or guess
    if not ssid:
        sys.exit("no network name")
    pw = getpass.getpass(f"Password for {ssid} (not shown, not saved): ")
    fd = os.open(port, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
    a = termios.tcgetattr(fd)
    a[0] = 0; a[1] = 0; a[2] = termios.CS8 | termios.CREAD | termios.CLOCAL; a[3] = 0
    termios.tcsetattr(fd, termios.TCSANOW, a)
    termios.tcflush(fd, termios.TCIOFLUSH)
    os.write(fd, f"WIFI {ssid}\t{pw}\n".encode()); termios.tcdrain(fd)
    del pw
    print("Joining (up to 20 s)...")
    buf, end = b"", time.time() + 25
    while time.time() < end and b"WIFI-" not in buf:
        r, _, _ = select.select([fd], [], [], 0.2)
        if r: buf += os.read(fd, 1024)
    time.sleep(0.2)
    try: buf += os.read(fd, 1024)
    except BlockingIOError: pass
    os.close(fd)
    line = next((l for l in buf.decode(errors="replace").splitlines() if l.startswith("WIFI-")), "")
    if line.startswith("WIFI-OK"):
        print(f"Joined. The Captain is at {line.split()[1]} (and captain.local). It remembers this network.")
    elif line:
        sys.exit("The Captain couldn't join: check the password, and that the network is 2.4 GHz.")
    else:
        sys.exit("No answer: is the Speaker tile open, and is this the Captain's port?")

if __name__ == "__main__":
    main()
