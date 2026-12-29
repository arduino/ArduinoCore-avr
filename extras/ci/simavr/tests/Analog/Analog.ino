// analogRead() with voltages set by the runner (sim.json): A0 = 2.5 V,
// A1 = 5 V, A2 = 0 V, A3 = 1 V, with a 5 V AVCC/AREF (on the Leonardo
// A0..A3 are ADC channels 7..4).
#include <ArduinoSimTest.h>

TEST(analog_read) {
  CHECK_NEAR(analogRead(A0), 512, 2);
  CHECK_NEAR(analogRead(A1), 1023, 1);
  CHECK_NEAR(analogRead(A2), 0, 1);
  CHECK_NEAR(analogRead(A3), 205, 2);
  // channel numbers work as well as pin numbers
  CHECK_NEAR(analogRead(0), 512, 2);
}

TEST(analog_reference) {
  // reference selection lands in ADMUX on the next conversion
  analogReference(DEFAULT);
  analogRead(A0);
  CHECK_EQUAL(ADMUX >> 6, DEFAULT);
  analogReference(EXTERNAL);
  analogRead(A0);
  CHECK_EQUAL(ADMUX >> 6, EXTERNAL);
  analogReference(DEFAULT);
  CHECK_NEAR(analogRead(A0), 512, 2);
}

TEST(analog_write) {
  // the PWM pin gets its timer's compare output enabled
  pinMode(9, OUTPUT);
  analogWrite(9, 128);
#if defined(OCR1A) && (defined(__AVR_ATmega328P__) || defined(__AVR_ATmega168__))
  CHECK_EQUAL(OCR1A, 128u);
  CHECK(TCCR1A & _BV(COM1A1));
#elif defined(__AVR_ATmega2560__)
  CHECK_EQUAL(OCR2B, 128);
  CHECK(TCCR2A & _BV(COM2B1));
#endif
  // 0 and 255 disconnect the timer and write the pin
  analogWrite(9, 255);
  CHECK_EQUAL(digitalRead(9), HIGH);
  analogWrite(9, 0);
  CHECK_EQUAL(digitalRead(9), LOW);
}

void setup() {
  SimTest.begin();
  RUN_TEST(analog_read);
  RUN_TEST(analog_reference);
  RUN_TEST(analog_write);
  SimTest.end();
}

void loop() {}
