// Serial (UART) receive path: the simulator types the "input" of sim.json
// into the console UART. Also checks that serialEvent() is called.
#include <ArduinoSimTest.h>

volatile int events = 0;
String eventData;

void serialEvent() {
  events++;
  while (SIMTEST_SERIAL.available()) eventData += (char)SIMTEST_SERIAL.read();
}

#if defined(USBCON) && defined(HAVE_HWSERIAL1)
// the console is Serial1 on native USB boards (see ArduinoSimTest.h)
void serialEvent1() { serialEvent(); }
#endif

TEST(write_api) {
  CHECK(SIMTEST_SERIAL);
  CHECK(SIMTEST_SERIAL.availableForWrite() > 0);
  CHECK_EQUAL(SIMTEST_SERIAL.write('#'), 1u);
  CHECK_EQUAL(SIMTEST_SERIAL.print(F("ok")), 2u);
  CHECK_EQUAL(SIMTEST_SERIAL.println(), 2u);
  SIMTEST_SERIAL.flush();
}

TEST(read_parse) {
  // Input is sent by the simulator once the UART receiver is enabled
  SIMTEST_SERIAL.setTimeout(500);
  CHECK_EQUAL(SIMTEST_SERIAL.parseInt(), 1234L);
  CHECK_NEAR(SIMTEST_SERIAL.parseFloat(), -5.25f, 0.001f);
  SIMTEST_SERIAL.read();  // the space
  CHECK_STRING(SIMTEST_SERIAL.readStringUntil('\n').c_str(), "hello world");
  CHECK_EQUAL(SIMTEST_SERIAL.peek(), (int)'Z');
  CHECK_EQUAL(SIMTEST_SERIAL.read(), (int)'Z');
  CHECK_EQUAL(SIMTEST_SERIAL.read(), (int)'\n');
}

TEST(rx_buffer_overflow) {
  // 100 bytes arrive at 200 ms while we are busy: the ring buffer keeps
  // the first SERIAL_RX_BUFFER_SIZE - 1 bytes and drops the rest.
  while (millis() < 230) {}
  CHECK_EQUAL(SIMTEST_SERIAL.available(), SERIAL_RX_BUFFER_SIZE - 1);
  int first = SIMTEST_SERIAL.read();
  CHECK_EQUAL(first, (int)'0');
  while (SIMTEST_SERIAL.available()) SIMTEST_SERIAL.read();
}

void setup() {
  SimTest.begin();
  RUN_TEST(write_api);
  RUN_TEST(read_parse);
  // Input timing is set in sim.json: the overflow input is sent at 200 ms,
  // the serialEvent input at 400 ms.
  RUN_TEST(rx_buffer_overflow);
}

// serialEvent() runs between loop() iterations, so this part lives in loop()
void loop() {
  if (millis() > 400 && eventData.endsWith("EVENT\n")) {
    SimTest.run(F("serial_event"), [] {
      CHECK(events >= 1);
      CHECK_STRING(eventData.c_str(), "EVENT\n");
    });
    SimTest.end();
  }
  if (millis() > 1000) {
    SimTest.run(F("serial_event"), [] {
      CHECK(events >= 1);  // serialEvent() never called
      CHECK_STRING(eventData.c_str(), "EVENT\n");
    });
    SimTest.end();
  }
}
