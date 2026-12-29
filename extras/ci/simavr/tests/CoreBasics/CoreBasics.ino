// Core functionality that needs no external stimulus: timing, digital I/O
// read back, math helpers, String, Print formatting and Stream parsing.
#include <ArduinoSimTest.h>

// Print into a RAM buffer, to check Print formatting exactly
class BufferPrint : public Print {
public:
  char buf[64];
  size_t len = 0;
  size_t write(uint8_t c) override {
    if (len >= sizeof(buf) - 1) return 0;
    buf[len++] = c;
    buf[len] = 0;
    return 1;
  }
  const char *str() { return buf; }
  void clear() { len = 0; buf[0] = 0; }
};

// Stream reading from a constant string, to check Stream parsing
class StringStream : public Stream {
public:
  explicit StringStream(const char *s) : s(s) { setTimeout(10); }
  int available() override { return strlen(s); }
  int read() override { return *s ? *s++ : -1; }
  int peek() override { return *s ? *s : -1; }
  size_t write(uint8_t) override { return 0; }
private:
  const char *s;
};

TEST(millis_delay) {
  unsigned long t0 = millis(), u0 = micros();
  delay(100);
  unsigned long dt = millis() - t0, du = micros() - u0;
  // delay() is timed with micros(); millis() advances in 1.024 ms steps
  // (with a double step every 41 ms), so it may read one off either way.
  CHECK(du >= 100000UL);
  CHECK(du <= 100100UL);
  CHECK(dt >= 99);
  CHECK(dt <= 101);
}

TEST(micros_delayMicroseconds) {
  unsigned long t0 = micros();
  delayMicroseconds(1000);
  unsigned long dt = micros() - t0;
  // the timer0 overflow ISR (once per 1024 us) and the micros() calls
  // themselves add some cycles on top of the busy loop
  CHECK_NEAR(dt, 1030UL, 40UL);
  // micros() must be monotonic across timer0 overflows
  unsigned long prev = micros();
  bool monotonic = true;
  for (int i = 0; i < 2000; i++) {
    unsigned long now = micros();
    if (now < prev) monotonic = false;
    prev = now;
  }
  CHECK(monotonic);
}

TEST(digital_write_read) {
  pinMode(LED_BUILTIN, OUTPUT);
  digitalWrite(LED_BUILTIN, HIGH);
  CHECK_EQUAL(digitalRead(LED_BUILTIN), HIGH);
  digitalWrite(LED_BUILTIN, LOW);
  CHECK_EQUAL(digitalRead(LED_BUILTIN), LOW);
#ifdef ARDUINO_API_VERSION
  // PinStatus / int compatibility of the api
  PinStatus s = digitalRead(LED_BUILTIN);
  CHECK(s == LOW);
#endif
}

TEST(math_helpers) {
  CHECK_EQUAL(map(512, 0, 1023, 0, 255), 127L);
  CHECK_EQUAL(constrain(300, 0, 255), 255);
  CHECK_EQUAL(min(3, 7), 3);
  CHECK_EQUAL(max(3, 7), 7);
  CHECK_EQUAL(abs(-5), 5);
  CHECK_EQUAL(bit(3), 8UL);
  uint8_t v = 0;
  bitSet(v, 2);
  CHECK_EQUAL(v, 4);
  CHECK_EQUAL(bitRead(v, 2), 1);
  CHECK_EQUAL(lowByte(0x1234), 0x34);
  CHECK_EQUAL(highByte(0x1234), 0x12);
  randomSeed(42);
  long a = random(1000);
  randomSeed(42);
  CHECK_EQUAL(random(1000), a);
  long r = random(10, 20);
  CHECK(r >= 10 && r < 20);
}

TEST(string_ops) {
  String s("Hello");
  s += ' ';
  s += F("World");
  s += 42;
  CHECK_STRING(s.c_str(), "Hello World42");
  CHECK_EQUAL(s.length(), 13u);
  CHECK_EQUAL(s.indexOf("World"), 6);
  CHECK_EQUAL(s.lastIndexOf('o'), 7);
  CHECK_STRING(s.substring(6, 11).c_str(), "World");
  s.toUpperCase();
  CHECK(s.startsWith("HELLO"));
  s.replace("WORLD", "AVR");
  CHECK_STRING(s.c_str(), "HELLO AVR42");
  CHECK_EQUAL(String("123").toInt(), 123L);
  CHECK_NEAR(String("2.5").toFloat(), 2.5f, 0.001f);
  CHECK_STRING(String(255, HEX).c_str(), "ff");
  CHECK_STRING(String(3.14159, 3).c_str(), "3.142");
  CHECK_STRING(String(-1.5f).c_str(), "-1.50");
  String t = "  trim me  ";
  t.trim();
  CHECK_STRING(t.c_str(), "trim me");
  CHECK(String("abc") < String("abs"));
  CHECK(String("abc").equalsIgnoreCase("ABC"));
  // all integer digits are printed: 35 characters, more than a short buffer
  // (avr-libc has 7 significant digits, the rest are zeros)
  String big;
  big += -1.0e30f;
  CHECK_EQUAL(big.length(), 35u);
  CHECK(big.startsWith("-1000000"));
  CHECK(big.endsWith(".00"));
  CHECK_EQUAL(String(1.0e30f, 2).length(), 34u);
  // shrinking replace, with matches at both ends
  String r("abcXYZabcXYZabc");
  r.replace("abc", "-");
  CHECK_STRING(r.c_str(), "-XYZ-XYZ-");
  CHECK_EQUAL(r.length(), 9u);
}

TEST(print_format) {
  BufferPrint p;
  p.print(-12345);
  CHECK_STRING(p.str(), "-12345");
  p.clear(); p.print(4294967295UL);
  CHECK_STRING(p.str(), "4294967295");
  p.clear(); p.print(0xBEEF, HEX);
  CHECK_STRING(p.str(), "BEEF");
  p.clear(); p.print(5, BIN);
  CHECK_STRING(p.str(), "101");
  p.clear(); p.print(8, OCT);
  CHECK_STRING(p.str(), "10");
  p.clear(); p.print((uint8_t)200);
  CHECK_STRING(p.str(), "200");
  p.clear(); p.print('x');
  CHECK_STRING(p.str(), "x");
  p.clear(); p.print(F("flash"));
  CHECK_STRING(p.str(), "flash");
  p.clear(); p.println();
  CHECK_STRING(p.str(), "\r\n");
  volatile double d = 1.999;
  p.clear(); p.print(d, 2);
  CHECK_STRING(p.str(), "2.00");
  d = -0.5;
  p.clear(); p.print(d);
  CHECK_STRING(p.str(), "-0.50");
  d = 3.14159;
  p.clear(); p.print(d, 0);
  CHECK_STRING(p.str(), "3");
  p.clear(); p.print(d, 4);
  CHECK_STRING(p.str(), "3.1416");
  d = 1e10;
  p.clear(); p.print(d);
  CHECK_STRING(p.str(), "ovf");
  d = NAN;
  p.clear(); p.print(d);
  CHECK_STRING(p.str(), "nan");
  d = INFINITY;
  p.clear(); p.print(d);
  CHECK_STRING(p.str(), "inf");
  CHECK_EQUAL(p.print(F("12345")), 5u);
}

TEST(stream_parse) {
  StringStream s1("  42 -17 3.75 word,next");
  CHECK_EQUAL(s1.parseInt(), 42L);
  CHECK_EQUAL(s1.parseInt(), -17L);
  CHECK_NEAR(s1.parseFloat(), 3.75f, 0.001f);
  s1.read();  // skip the space
  CHECK_STRING(s1.readStringUntil(',').c_str(), "word");
  char buf[8] = {0};
  CHECK_EQUAL(s1.readBytes(buf, 4), 4u);
  CHECK_STRING(buf, "next");

  StringStream s2("key=value;");
  CHECK(s2.find("key="));
  char out[8] = {0};
  CHECK_EQUAL(s2.readBytesUntil(';', out, sizeof(out) - 1), 5u);
  CHECK_STRING(out, "value");

  StringStream s3("");
  unsigned long t0 = millis();
  CHECK_EQUAL(s3.parseInt(), 0L);   // times out
  CHECK(millis() - t0 >= 10);
}

void setup() {
  SimTest.begin();
  RUN_TEST(millis_delay);
  RUN_TEST(micros_delayMicroseconds);
  RUN_TEST(digital_write_read);
  RUN_TEST(math_helpers);
  RUN_TEST(string_ops);
  RUN_TEST(print_format);
  RUN_TEST(stream_parse);
  SimTest.end();
}

void loop() {}
