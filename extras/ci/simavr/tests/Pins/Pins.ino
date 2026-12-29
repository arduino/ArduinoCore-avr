// Digital I/O, external interrupts, tone() and pulseIn() through a
// simulated wire from pin 3 (output) to pin 2 (input, INTx).
// The connection is made by the runner, see sim.json.
#include <ArduinoSimTest.h>

const uint8_t OUT_PIN = 3;
const uint8_t IN_PIN = 2;

volatile unsigned edges = 0;
void countEdge() { edges++; }

static void pulses(int n) {
  for (int i = 0; i < n; i++) {
    digitalWrite(OUT_PIN, HIGH);
    delayMicroseconds(20);
    digitalWrite(OUT_PIN, LOW);
    delayMicroseconds(20);
  }
}

TEST(loopback) {
  pinMode(OUT_PIN, OUTPUT);
  pinMode(IN_PIN, INPUT);
  digitalWrite(OUT_PIN, HIGH);
  CHECK_EQUAL(digitalRead(IN_PIN), HIGH);
  digitalWrite(OUT_PIN, LOW);
  CHECK_EQUAL(digitalRead(IN_PIN), LOW);
#ifdef ARDUINO_API_VERSION
  // the API's PinStatus / PinMode enums are accepted too
  PinStatus s = HIGH;
  digitalWrite(OUT_PIN, s);
  CHECK(digitalRead(IN_PIN) == HIGH);
  digitalWrite(OUT_PIN, LOW);
#endif
}

TEST(pin_maps) {
  CHECK(digitalPinToInterrupt(IN_PIN) != NOT_AN_INTERRUPT);
  CHECK(digitalPinToPort(OUT_PIN) != NOT_A_PIN);
  CHECK(digitalPinToBitMask(OUT_PIN) != 0);
  // INPUT_PULLUP sets the PORT bit
  pinMode(IN_PIN, INPUT_PULLUP);
  CHECK(*portOutputRegister(digitalPinToPort(IN_PIN)) & digitalPinToBitMask(IN_PIN));
  pinMode(IN_PIN, INPUT);
  CHECK(!(*portOutputRegister(digitalPinToPort(IN_PIN)) & digitalPinToBitMask(IN_PIN)));
}

TEST(attach_interrupt) {
  // the pull-up test above left the input high in the simulator's edge
  // detector: one pulse brings it back in sync with the wire
  pulses(1);
  edges = 0;
  attachInterrupt(digitalPinToInterrupt(IN_PIN), countEdge, RISING);
  pulses(5);
  CHECK_EQUAL(edges, 5u);
  detachInterrupt(digitalPinToInterrupt(IN_PIN));

  edges = 0;
  attachInterrupt(digitalPinToInterrupt(IN_PIN), countEdge, CHANGE);
  pulses(5);
  CHECK_EQUAL(edges, 10u);
  detachInterrupt(digitalPinToInterrupt(IN_PIN));

  edges = 0;
  attachInterrupt(digitalPinToInterrupt(IN_PIN), countEdge, FALLING);
  pulses(3);
  CHECK_EQUAL(edges, 3u);
  detachInterrupt(digitalPinToInterrupt(IN_PIN));

  edges = 0;
  pulses(3);
  CHECK_EQUAL(edges, 0u);
}

TEST(tone_pulsein) {
  tone(OUT_PIN, 1000);  // 500 us high, 500 us low
  unsigned long high = pulseIn(IN_PIN, HIGH, 20000);
  unsigned long low = pulseIn(IN_PIN, LOW, 20000);
  CHECK_NEAR(high, 500UL, 25UL);
  CHECK_NEAR(low, 500UL, 25UL);
  unsigned long longHigh = pulseInLong(IN_PIN, HIGH, 20000);
  CHECK_NEAR(longHigh, 500UL, 25UL);
  noTone(OUT_PIN);
  CHECK_EQUAL(digitalRead(IN_PIN), LOW);
  // nothing toggles any more: pulseIn() times out
  CHECK_EQUAL(pulseIn(IN_PIN, HIGH, 5000), 0UL);

  // tone() with a duration stops by itself
  tone(OUT_PIN, 2000, 20);
  // pulseIn() calibration is coarse at 8 MHz (224..236 us measured)
  CHECK_NEAR(pulseIn(IN_PIN, HIGH, 20000), 250UL, 30UL);
  delay(30);
  CHECK_EQUAL(pulseIn(IN_PIN, HIGH, 5000), 0UL);
}

TEST(shift_out) {
  // shiftOut() on the looped-back pin used as data line (pin 4 is the
  // unobserved clock): 0b10101010 has four separate high bits, so the data
  // line has four rising edges.
  edges = 0;
  pinMode(4, OUTPUT);  // clock, not observed
  attachInterrupt(digitalPinToInterrupt(IN_PIN), countEdge, RISING);
  digitalWrite(OUT_PIN, LOW);
  shiftOut(OUT_PIN, 4, MSBFIRST, 0b10101010);  // 4 separate high bits
  digitalWrite(OUT_PIN, LOW);
  detachInterrupt(digitalPinToInterrupt(IN_PIN));
  CHECK_EQUAL(edges, 4u);
}

void setup() {
  SimTest.begin();
  RUN_TEST(loopback);
  RUN_TEST(pin_maps);
  RUN_TEST(attach_interrupt);
  RUN_TEST(tone_pulsein);
  RUN_TEST(shift_out);
  SimTest.end();
}

void loop() {}
