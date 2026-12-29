/*
  ArduinoSimTest - minimal on-target unit test harness for AVR.

  It prints the same markers as the Arduino_Testing library from
  Arduino_CoreTesting, so the same tooling can parse the results, but it
  fits small AVRs (no STL, a few hundred bytes of flash).

    #include <ArduinoSimTest.h>

    TEST(addition) {
      CHECK(1 + 1 == 2);
      CHECK_EQUAL(2 + 2, 4);
    }

    void setup() {
      SimTest.begin();
      RUN_TEST(addition);
      SimTest.end();      // prints the summary and stops the simulator
    }
    void loop() {}

  Output:
    using Arduino_Testing library
    Test "addition" terminated: Success
    ARESULT "tests" = "1"
    ARESULT "failures" = "0"
    Execution Terminated

  Copyright (c) 2026 Arduino SA. Licensed under the GNU LGPL 2.1 or later.
*/
#pragma once

#include <Arduino.h>
#include <string.h>
#include <avr/interrupt.h>
#include <avr/sleep.h>

#ifndef SIMTEST_SERIAL
  #if defined(USBCON) && defined(HAVE_HWSERIAL1)
    // USB boards: USB is only connected to a host with -U (and may
    // be the thing under test), so report on the first UART
    #define SIMTEST_SERIAL Serial1
  #else
    #define SIMTEST_SERIAL Serial
  #endif
#endif

#ifndef SIMTEST_BAUD
  #define SIMTEST_BAUD 115200
#endif

class SimTestClass {
public:
  void begin() {
    SIMTEST_SERIAL.begin(SIMTEST_BAUD);
    SIMTEST_SERIAL.println(F("using Arduino_Testing library"));
  }

  void run(const __FlashStringHelper *name, void (*test)()) {
    current_ok = true;
    // drain pending output so its TX interrupts don't disturb timing tests
    SIMTEST_SERIAL.flush();
    test();
    tests++;
    if (!current_ok) failures++;
    SIMTEST_SERIAL.print(F("Test \""));
    SIMTEST_SERIAL.print(name);
    SIMTEST_SERIAL.print(F("\" terminated: "));
    SIMTEST_SERIAL.println(current_ok ? F("Success") : F("Fail"));
  }

  // Returns the condition, so a test can bail out with
  // "if (!CHECK(...)) return;"
  bool check(bool ok, const __FlashStringHelper *expr, int line) {
    if (!ok) fail(expr, line);
    return ok;
  }

  template <typename A, typename B>
  bool checkEqual(const A &actual, const B &expected, const __FlashStringHelper *expr, int line) {
    bool ok = (actual == expected);
    if (!ok) {
      fail(expr, line);
      SIMTEST_SERIAL.print(F("    actual:   "));
      SIMTEST_SERIAL.println(actual);
      SIMTEST_SERIAL.print(F("    expected: "));
      SIMTEST_SERIAL.println(expected);
    }
    return ok;
  }

  bool checkString(const char *actual, const char *expected, const __FlashStringHelper *expr, int line) {
    bool ok = strcmp(actual, expected) == 0;
    if (!ok) {
      fail(expr, line);
      SIMTEST_SERIAL.print(F("    actual:   \""));
      SIMTEST_SERIAL.print(actual);
      SIMTEST_SERIAL.println('"');
      SIMTEST_SERIAL.print(F("    expected: \""));
      SIMTEST_SERIAL.print(expected);
      SIMTEST_SERIAL.println('"');
    }
    return ok;
  }

  template <typename A, typename B, typename T>
  bool checkNear(const A &actual, const B &expected, const T &tolerance, const __FlashStringHelper *expr, int line) {
    bool ok = (actual >= expected - tolerance) && (actual <= expected + tolerance);
    if (!ok) {
      fail(expr, line);
      SIMTEST_SERIAL.print(F("    actual:   "));
      SIMTEST_SERIAL.println(actual);
      SIMTEST_SERIAL.print(F("    expected: "));
      SIMTEST_SERIAL.print(expected);
      SIMTEST_SERIAL.print(F(" +/- "));
      SIMTEST_SERIAL.println(tolerance);
    }
    return ok;
  }

  // Free form key/value results, collected by the test runner
  template <typename V>
  void report(const __FlashStringHelper *key, const V &value) {
    SIMTEST_SERIAL.print(F("ARESULT \""));
    SIMTEST_SERIAL.print(key);
    SIMTEST_SERIAL.print(F("\" = \""));
    SIMTEST_SERIAL.print(value);
    SIMTEST_SERIAL.println('"');
  }

  unsigned failureCount() const { return failures; }

  // Print the summary and stop: sleeping with interrupts disabled makes
  // simavr end the simulation. On real hardware the board just halts.
  void end() {
    report(F("tests"), tests);
    report(F("failures"), failures);
    SIMTEST_SERIAL.println(F("Execution Terminated"));
    SIMTEST_SERIAL.flush();
    halt();
  }

  static void halt() {
    cli();
    set_sleep_mode(SLEEP_MODE_PWR_DOWN);
    sleep_enable();
    for (;;) sleep_cpu();
  }

private:
  void fail(const __FlashStringHelper *expr, int line) {
    current_ok = false;
    SIMTEST_SERIAL.print(F("  FAILED line "));
    SIMTEST_SERIAL.print(line);
    SIMTEST_SERIAL.print(F(": "));
    SIMTEST_SERIAL.println(expr);
  }

  bool current_ok = true;
  unsigned tests = 0;
  unsigned failures = 0;
};

static SimTestClass SimTest;

#define TEST(name) static void simtest_##name()
#define RUN_TEST(name) SimTest.run(F(#name), simtest_##name)
#define CHECK(cond) SimTest.check((cond), F(#cond), __LINE__)
#define CHECK_EQUAL(actual, expected) SimTest.checkEqual((actual), (expected), F(#actual " == " #expected), __LINE__)
#define CHECK_STRING(actual, expected) SimTest.checkString((actual), (expected), F(#actual " == " #expected), __LINE__)
#define CHECK_NEAR(actual, expected, tol) SimTest.checkNear((actual), (expected), (tol), F(#actual " ~= " #expected), __LINE__)
#define REPORT(key, value) SimTest.report(F(key), (value))
