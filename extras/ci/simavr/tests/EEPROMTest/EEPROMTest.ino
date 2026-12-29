#include <ArduinoSimTest.h>
#include <EEPROM.h>

struct Record {
  long id;
  float value;
  char name[6];
};

TEST(size) {
  CHECK_EQUAL(EEPROM.length(), (uint16_t)(E2END + 1));
}

TEST(read_write_update) {
  EEPROM.write(0, 0x42);
  CHECK_EQUAL(EEPROM.read(0), 0x42);
  EEPROM.update(0, 0x43);
  CHECK_EQUAL(EEPROM.read(0), 0x43);
  EEPROM[1] = 7;
  EEPROM[1] += 3;
  CHECK_EQUAL((uint8_t)EEPROM[1], 10);
  int last = EEPROM.length() - 1;
  EEPROM.write(last, 0x99);
  CHECK_EQUAL(EEPROM.read(last), 0x99);
}

TEST(put_get) {
  Record in = {123456L, 2.5f, "abcde"};
  EEPROM.put(16, in);
  Record out;
  EEPROM.get(16, out);
  CHECK_EQUAL(out.id, 123456L);
  CHECK_EQUAL(out.value, 2.5f);
  CHECK_STRING(out.name, "abcde");
}

TEST(iterate) {
  for (int i = 32; i < 64; i++) EEPROM.write(i, i);
  int sum = 0;
  for (int i = 32; i < 64; i++) sum += EEPROM[i];
  CHECK_EQUAL(sum, (32 + 63) * 32 / 2);
}

void setup() {
  SimTest.begin();
  RUN_TEST(size);
  RUN_TEST(read_write_update);
  RUN_TEST(put_get);
  RUN_TEST(iterate);
  SimTest.end();
}

void loop() {}
