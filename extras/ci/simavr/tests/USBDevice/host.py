#!/usr/bin/env python3
"""Host side of the USBDevice test, run by run_tests.py next to the simulator.

The simulated Leonardo shows up on vhci_hcd; this finds it in sysfs, checks
what the kernel enumerated and exchanges data with the sketch over cdc_acm
(/dev/ttyACM*) and hidraw, following the sketch's test order. The number of
failed host checks is sent to the sketch at the end ("BYE <n>"), and is the
exit status.
"""

import glob
import os
import select
import sys
import termios
import time
import tty
from pathlib import Path

VID, PID = 0x2341, 0x8036
PRODUCT, MANUFACTURER = "Arduino Leonardo", "Arduino LLC"
BULK_BYTES = 1000
HID_REPORTS = 4
TIMEOUT = 20
HID_REPORT_DESCRIPTOR = bytes([
    0x06, 0x00, 0xFF, 0x09, 0x01, 0xA1, 0x01, 0x85, 0x01, 0x15, 0x00,
    0x26, 0xFF, 0x00, 0x75, 0x08, 0x95, 0x08, 0x09, 0x02, 0x81, 0x02, 0xC0])

failures = 0
t0 = time.monotonic()


def log(text):
    print("%7.3f %s" % (time.monotonic() - t0, text), flush=True)


def check(ok, what):
    global failures
    log(("ok    " if ok else "FAIL  ") + what)
    if not ok:
        failures += 1
    return ok


def wait_for(fn, what, timeout=TIMEOUT):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        r = fn()
        if r:
            return r
        time.sleep(0.05)
    raise TimeoutError("timed out waiting for " + what)


def read_attr(d, name):
    try:
        return (d / name).read_text().strip()
    except OSError:
        return ""


def find_device():
    for d in Path("/sys/bus/usb/devices").iterdir():
        if (read_attr(d, "idVendor") == "%04x" % VID and
                read_attr(d, "idProduct") == "%04x" % PID and
                read_attr(d, "bConfigurationValue")):
            return d
    return None


class Tty:
    def __init__(self, path):
        self.fd = os.open(path, os.O_RDWR | os.O_NOCTTY)  # raises DTR
        tty.setraw(self.fd)
        attrs = termios.tcgetattr(self.fd)
        attrs[4] = attrs[5] = termios.B57600
        attrs[2] = (attrs[2] & ~(termios.CSTOPB | termios.PARENB | termios.CSIZE)) | termios.CS8
        termios.tcsetattr(self.fd, termios.TCSANOW, attrs)
        self.buf = b""

    def write(self, data):
        while data:
            data = data[os.write(self.fd, data):]

    def read(self, n, timeout=TIMEOUT):
        deadline = time.monotonic() + timeout
        while len(self.buf) < n:
            left = deadline - time.monotonic()
            if left <= 0 or not select.select([self.fd], [], [], left)[0]:
                break
            self.buf += os.read(self.fd, 4096)
        data, self.buf = self.buf[:n], self.buf[n:]
        return data

    def readline(self, timeout=TIMEOUT):
        deadline = time.monotonic() + timeout
        while b"\n" not in self.buf:
            left = deadline - time.monotonic()
            if left <= 0 or not select.select([self.fd], [], [], left)[0]:
                break
            self.buf += os.read(self.fd, 4096)
        line, sep, rest = self.buf.partition(b"\n")
        self.buf = rest if sep else b""
        return line.rstrip(b"\r").decode("latin-1")


def read_report(fd, timeout=TIMEOUT):
    if not select.select([fd], [], [], timeout)[0]:
        return b""
    return os.read(fd, 64)


def main():
    dev = wait_for(find_device, "the USB device to be configured")
    log("found %s on %s" % (dev.name, read_attr(dev, "speed") + " Mbit/s"))
    check(read_attr(dev, "product") == PRODUCT, "product string %r" % read_attr(dev, "product"))
    check(read_attr(dev, "manufacturer") == MANUFACTURER,
          "manufacturer string %r" % read_attr(dev, "manufacturer"))
    check(read_attr(dev, "bNumInterfaces") == "3", "3 interfaces (CDC + HID)")

    ttys = wait_for(lambda: glob.glob("%s/%s:1.0/tty/ttyACM*" % (dev, dev.name)), "ttyACM")
    node = "/dev/" + os.path.basename(ttys[0])
    wait_for(lambda: os.path.exists(node), node)
    driver = Path("%s/%s:1.0/driver" % (dev, dev.name)).resolve().name
    check(driver == "cdc_acm", "%s bound to %s" % (driver, node))
    port = Tty(node)
    try:
        port.write(b"PING\n")
        check(port.readline() == "PONG", "PING -> PONG")

        port.write(bytes((i * 7 + 3) & 0xFF for i in range(BULK_BYTES)))
        reply = port.readline()
        check(reply == "GOT %d 0" % BULK_BYTES, "host to device %d bytes: %r" % (BULK_BYTES, reply))

        data = port.read(BULK_BYTES)
        good = data == bytes((i * 13 + 5) & 0xFF for i in range(BULK_BYTES))
        check(good, "device to host %d bytes (got %d)" % (BULK_BYTES, len(data)))
        port.write(b"OK %d\n" % len(data) if good else b"BAD %d\n" % len(data))

        hidraw = wait_for(lambda: glob.glob("%s/%s:1.2/*/hidraw/hidraw*" % (dev, dev.name)),
                          "hidraw", timeout=10)
        hid_dir = Path(hidraw[0]).parent.parent
        desc = (hid_dir / "report_descriptor").read_bytes()
        check(desc == HID_REPORT_DESCRIPTOR, "HID report descriptor (%d bytes)" % len(desc))
        hid_node = "/dev/" + os.path.basename(hidraw[0])
        wait_for(lambda: os.path.exists(hid_node), hid_node)
        hid = os.open(hid_node, os.O_RDONLY)
        try:
            port.write(b"HID\n")
            got = 0
            for i in range(HID_REPORTS):
                report = read_report(hid)
                expected = bytes([1] + [i * 16 + j for j in range(8)])
                if check(report == expected, "HID report %d %s" % (i, report.hex())):
                    got += 1
            port.write(b"HID OK %d\n" % got)
        finally:
            os.close(hid)
    finally:
        port.write(b"BYE %d\n" % failures)
        # give the sketch the time to read it before the port closes
        time.sleep(0.2)
        os.close(port.fd)
    log("%d host check(s) failed" % failures)
    return 1 if failures else 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (TimeoutError, OSError) as e:
        log("FAIL  %s" % e)
        sys.exit(1)
