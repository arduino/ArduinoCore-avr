// SPI with MISO wired to MOSI by the runner (-s): every transfer returns
// the byte that was sent. Checks the register setup of SPISettings and the
// HardwareSPI interface of the ArduinoCore-api.
#include <ArduinoSimTest.h>
#include <SPI.h>

// Expected SPR1:SPR0 bits in SPCR and SPI2X in SPSR for a clock: the
// fastest divider (2..128) that doesn't exceed the requested clock.
struct Div { uint8_t spr; uint8_t spi2x; };
static Div expectedDivider(uint32_t clock) {
  static const Div table[] = {{0, 1}, {0, 0}, {1, 1}, {1, 0}, {2, 1}, {2, 0}, {3, 0}};
  uint8_t i = 0;
  while (i < 6 && F_CPU / (2UL << i) > clock) i++;
  return table[i];
}

static uint8_t spcrFor(uint32_t clock, uint8_t mode_bits) {
  return _BV(SPE) | _BV(MSTR) | mode_bits | expectedDivider(clock).spr;
}

static uint8_t spi2xFor(uint32_t clock) {
  return expectedDivider(clock).spi2x ? _BV(SPI2X) : 0;
}

TEST(settings_registers) {
  SPI.begin();
  CHECK(SPCR & _BV(SPE));
  CHECK(SPCR & _BV(MSTR));

  SPI.beginTransaction(SPISettings(4000000, MSBFIRST, SPI_MODE0));
  CHECK_EQUAL(SPCR, spcrFor(4000000, 0));
  CHECK_EQUAL(SPSR & _BV(SPI2X), spi2xFor(4000000));
  SPI.endTransaction();

  SPI.beginTransaction(SPISettings(1000000, LSBFIRST, SPI_MODE3));
  CHECK_EQUAL(SPCR, spcrFor(1000000, _BV(DORD) | _BV(CPOL) | _BV(CPHA)));
  CHECK_EQUAL(SPSR & _BV(SPI2X), spi2xFor(1000000));
  SPI.endTransaction();

  SPI.beginTransaction(SPISettings(F_CPU / 2, MSBFIRST, SPI_MODE1));  // fastest
  CHECK_EQUAL(SPCR, spcrFor(F_CPU / 2, _BV(CPHA)));
  CHECK_EQUAL(SPSR & _BV(SPI2X), _BV(SPI2X));
  SPI.endTransaction();

  SPI.beginTransaction(SPISettings(100000, MSBFIRST, SPI_MODE2));  // slow
  CHECK_EQUAL(SPCR, spcrFor(100000, _BV(CPOL)));
  CHECK_EQUAL(SPSR & _BV(SPI2X), spi2xFor(100000));
  SPI.endTransaction();

  // default settings: 4 MHz, MSB first, mode 0
  SPI.beginTransaction(SPISettings());
  CHECK_EQUAL(SPCR, spcrFor(4000000, 0));
  SPI.endTransaction();
}

TEST(transfer_loopback) {
  SPI.beginTransaction(SPISettings(4000000, MSBFIRST, SPI_MODE0));
  CHECK_EQUAL(SPI.transfer(0x5A), 0x5A);
  CHECK_EQUAL(SPI.transfer(0xC3), 0xC3);
  CHECK_EQUAL(SPI.transfer16(0x1234), 0x1234);
  uint8_t buf[8] = {1, 2, 3, 4, 5, 6, 7, 8};
  SPI.transfer(buf, sizeof(buf));
  bool same = true;
  for (uint8_t i = 0; i < sizeof(buf); i++) same &= buf[i] == i + 1;
  CHECK(same);
  SPI.endTransaction();
}

#ifdef ARDUINO_API_VERSION  // cores based on ArduinoCore-api
TEST(hardware_spi_interface) {
  // libraries written against the ArduinoCore-api take a HardwareSPI&
  arduino::HardwareSPI &bus = SPI;
  arduino::HardwareSPI *ptr = &SPI;
  CHECK(ptr == &bus);
  bus.beginTransaction(SPISettings(1000000, LSBFIRST, SPI_MODE3));
  CHECK_EQUAL(SPCR, spcrFor(1000000, _BV(DORD) | _BV(CPOL) | _BV(CPHA)));
  CHECK_EQUAL(bus.transfer(0xA5), 0xA5);
  CHECK_EQUAL(ptr->transfer16(0xBEEF), 0xBEEF);
  bus.endTransaction();
}
#endif

TEST(end) {
  SPI.end();
  CHECK(!(SPCR & _BV(SPE)));
}

void setup() {
  SimTest.begin();
  RUN_TEST(settings_registers);
  RUN_TEST(transfer_loopback);
#ifdef ARDUINO_API_VERSION
  RUN_TEST(hardware_spi_interface);
#endif
  RUN_TEST(end);
  SimTest.end();
}

void loop() {}
