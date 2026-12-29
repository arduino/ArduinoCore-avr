// Wire setup without a device on the bus: register values, the NACK path
// and the HardwareI2C interface of the ArduinoCore-api.
#include <ArduinoSimTest.h>
#include <Wire.h>

TEST(begin_clock) {
  Wire.begin();
  CHECK(TWCR & _BV(TWEN));
  CHECK_EQUAL(TWSR & 0x03, 0);  // prescaler 1
  CHECK_EQUAL(TWBR, (uint8_t)(((F_CPU / 100000UL) - 16) / 2));
  Wire.setClock(400000);
  CHECK_EQUAL(TWBR, (uint8_t)(((F_CPU / 400000UL) - 16) / 2));
  Wire.setClock(100000);
}

TEST(no_device) {
  Wire.beginTransmission(0x42);
  Wire.write(1);
  uint8_t r = Wire.endTransmission();
  REPORT("endTransmission", r);
  CHECK(r != 0);  // nobody acknowledges
  CHECK_EQUAL(Wire.requestFrom(0x42, 2), 0);
  CHECK_EQUAL(Wire.available(), 0);
}

#ifdef ARDUINO_API_VERSION  // cores based on ArduinoCore-api
TEST(hardware_i2c_interface) {
  arduino::HardwareI2C &i2c = Wire;
  i2c.setClock(400000);
  CHECK_EQUAL(TWBR, (uint8_t)(((F_CPU / 400000UL) - 16) / 2));
  i2c.beginTransmission(0x42);
  i2c.write(1);
  CHECK(i2c.endTransmission(true) != 0);
  CHECK_EQUAL(i2c.requestFrom(0x42, (size_t)2), (size_t)0);
  i2c.setClock(100000);
}
#endif

TEST(end) {
  Wire.end();
  CHECK(!(TWCR & _BV(TWEN)));
}

void setup() {
  SimTest.begin();
  RUN_TEST(begin_clock);
  RUN_TEST(no_device);
#ifdef ARDUINO_API_VERSION
  RUN_TEST(hardware_i2c_interface);
#endif
  RUN_TEST(end);
  SimTest.end();
}

void loop() {}
