// Native USB (ATmega32U4): the simulated USB device is plugged into the Linux
// vhci_hcd over USB/IP (arduino_sim -U), so the real kernel enumerates it and
// binds cdc_acm and usbhid. host.py drives the host side over /dev/ttyACM*
// and /dev/hidraw* while this sketch checks the device side; the results
// are reported on Serial1 as usual.
#include <ArduinoSimTest.h>
#include <HID.h>

// Vendor defined HID collection, so the kernel only creates a hidraw node:
// report id 1 with 8 input bytes.
static const uint8_t hidReportDescriptor[] PROGMEM = {
  0x06, 0x00, 0xFF,  // Usage Page (Vendor Defined 0xFF00)
  0x09, 0x01,        // Usage (0x01)
  0xA1, 0x01,        // Collection (Application)
  0x85, 0x01,        //   Report ID (1)
  0x15, 0x00,        //   Logical Minimum (0)
  0x26, 0xFF, 0x00,  //   Logical Maximum (255)
  0x75, 0x08,        //   Report Size (8)
  0x95, 0x08,        //   Report Count (8)
  0x09, 0x02,        //   Usage (0x02)
  0x81, 0x02,        //   Input (Data, Variable, Absolute)
  0xC0               // End Collection
};

// Registered from a constructor, like the Keyboard and Mouse libraries do,
// so the descriptor is in place before the host enumerates the device.
static struct HidRegistration {
  HidRegistration() {
    static HIDSubDescriptor node(hidReportDescriptor, sizeof(hidReportDescriptor));
    HID().AppendDescriptor(&node);
  }
} hidRegistration;

static const unsigned long TIMEOUT = 15000;
static const unsigned BULK_BYTES = 1000;
static const uint8_t HID_REPORTS = 4;

static char line[32];

static bool readLine() {
  Serial.setTimeout(TIMEOUT);
  size_t n = Serial.readBytesUntil('\n', line, sizeof(line) - 1);
  line[n] = 0;
  return n > 0;
}

static uint8_t hostPattern(unsigned i) { return (uint8_t)(i * 7 + 3); }
static uint8_t devicePattern(unsigned i) { return (uint8_t)(i * 13 + 5); }

TEST(usb_configured) {
  unsigned long t0 = millis();
  while (!USBDevice.configured() && millis() - t0 < TIMEOUT) delay(1);
  CHECK(USBDevice.configured());
}

TEST(cdc_opened) {
  // the host opening /dev/ttyACM* raises DTR
  unsigned long t0 = millis();
  while (!Serial && millis() - t0 < TIMEOUT) {}
  CHECK(Serial.dtr());
}

TEST(cdc_ping) {
  if (!CHECK(readLine())) return;
  CHECK_STRING(line, "PING");
  Serial.println("PONG");
}

TEST(cdc_line_coding) {
  // set by the host with tcsetattr() before sending PING
  CHECK_EQUAL(Serial.baud(), 57600UL);
  CHECK_EQUAL(Serial.numbits(), 8);
  CHECK_EQUAL(Serial.paritytype(), 0);
  CHECK_EQUAL(Serial.stopbits(), 0);
}

TEST(cdc_host_to_device) {
  // more than a packet, more than the CDC receive buffer
  unsigned received = 0, errors = 0;
  unsigned long t0 = millis();
  while (received < BULK_BYTES && millis() - t0 < TIMEOUT) {
    int c = Serial.read();
    if (c < 0) continue;
    if ((uint8_t)c != hostPattern(received)) errors++;
    received++;
  }
  CHECK_EQUAL(received, BULK_BYTES);
  CHECK_EQUAL(errors, 0U);
  Serial.print("GOT ");
  Serial.print(received);
  Serial.print(' ');
  Serial.println(errors);
}

TEST(cdc_device_to_host) {
  uint8_t chunk[50];
  size_t written = 0;
  for (unsigned i = 0; i < BULK_BYTES; i += sizeof(chunk)) {
    for (unsigned j = 0; j < sizeof(chunk); j++) chunk[j] = devicePattern(i + j);
    written += Serial.write(chunk, sizeof(chunk));
  }
  CHECK_EQUAL(written, (size_t)BULK_BYTES);
  if (!CHECK(readLine())) return;
  CHECK_STRING(line, "OK 1000");
}

TEST(hid_reports) {
  // wait until the host has opened hidraw, so its interrupt URB is queued
  if (!CHECK(readLine())) return;
  CHECK_STRING(line, "HID");
  for (uint8_t i = 0; i < HID_REPORTS; i++) {
    uint8_t report[8];
    for (uint8_t j = 0; j < sizeof(report); j++) report[j] = i * 16 + j;
    CHECK_EQUAL(HID().SendReport(1, report, sizeof(report)), 9);
  }
  if (!CHECK(readLine())) return;
  CHECK_STRING(line, "HID OK 4");
}

TEST(host_checks) {
  // the host reports how many of its own checks failed
  if (!CHECK(readLine())) return;
  CHECK_STRING(line, "BYE 0");
}

void setup() {
  SimTest.begin();
  RUN_TEST(usb_configured);
  RUN_TEST(cdc_opened);
  RUN_TEST(cdc_ping);
  RUN_TEST(cdc_line_coding);
  RUN_TEST(cdc_host_to_device);
  RUN_TEST(cdc_device_to_host);
  RUN_TEST(hid_reports);
  RUN_TEST(host_checks);
  SimTest.end();
}

void loop() {}
