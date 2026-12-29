# simavr hardware tests

On-target tests for the core, run on simulated boards with
[simavr](https://github.com/buserror/simavr), so the CI checks that things
really work (timing, serial, pins, interrupts, ADC, SPI, I2C, EEPROM) and not
only that they compile. The workflow is `.github/workflows/simavr-tests.yml`.

```
extras/ci/simavr/
├── run_tests.py                 build + run + parse, writes a CI summary
├── runner/arduino_sim.c         small simavr front end (test bench wiring)
├── libraries/ArduinoSimTest/    tiny test harness used by the sketches
└── tests/<Name>/<Name>.ino      one sketch per test group
             └── sim.json        optional: runner arguments for this test
```

## Writing tests

```cpp
#include <ArduinoSimTest.h>

TEST(addition) {
  CHECK(1 + 1 == 2);
  CHECK_EQUAL(2 + 2, 4);
  CHECK_NEAR(analogRead(A0), 512, 2);
  CHECK_STRING(String(42).c_str(), "42");
}

void setup() {
  SimTest.begin();
  RUN_TEST(addition);
  SimTest.end();   // prints the summary and stops the simulation
}
void loop() {}
```

The output uses the same markers as the Arduino_Testing library of
Arduino_CoreTesting (`Test "x" terminated: Success`, `ARESULT "k" = "v"`,
`Execution Terminated`), on `Serial` (`Serial1` on USB boards).
`SimTest.end()` halts the MCU with interrupts disabled, which ends the
simulation; a test that never gets there fails on the simulated time limit.

`sim.json` sets up the test bench:

```json
{
  "args":    ["-I", "200", "-i", "text sent to Serial at 200 ms\n"],
  "boards":  {"uno": ["-p", "D3:D2"], "mega": ["-p", "E5:E4"]},
  "skip":    ["pro8"],
  "timeout": 5
}
```

Runner options:

| option | meaning |
|---|---|
| `-m mcu -f hz` | MCU and clock (set by `run_tests.py` from the board) |
| `-t s` | simulated time limit in seconds (default 10) |
| `-u n` | UART used as console (default 0) |
| `-I ms` `-i str` | send `str` (C escapes) to the console RX at `ms`, once the sketch enabled the receiver; repeat for more chunks. Input is paced, it never overruns the UART |
| `-x a:b` | connect UART `a` TX to UART `b` RX |
| `-p D3:D2` | wire output of port pin D3 to input D2 (AVR port names, not Arduino pin numbers) |
| `-a ch:mV` | voltage on ADC channel `ch` (AVCC = AREF = 5 V) |
| `-s` | SPI loopback (MISO = MOSI) |
| `-v` | verbose simavr logging |

Exit status: 0 the sketch halted, 2 time limit reached, 3 crash, 1 usage error.

## Running locally (Linux or WSL)

```sh
sudo apt-get install libelf-dev gcc-avr avr-libc
git clone --branch v1.8 https://github.com/buserror/simavr ~/simavr
make -C ~/simavr/simavr RELEASE=1
make -C extras/ci/simavr/runner SIMAVR=~/simavr

# the repository must be installed as a platform, e.g. in the sketchbook:
#   ~/Arduino/hardware/dev/avr -> this repository
# plus "arduino-cli core install arduino:avr" for the toolchain
python3 extras/ci/simavr/run_tests.py --vendor dev --board uno --board mega -v
```

`--test Name` runs a single sketch, `--json` saves the full output.
Build directories (`--build-root`, default `build-simavr`) are reused between
runs; arduino-cli decides what to rebuild from file timestamps, so after
restoring older files (e.g. `git checkout`, `rsync -a`) add
`--cli-arg --clean` to avoid testing stale objects.

## Boards and limits

| id | board | simulated MCU |
|---|---|---|
| `uno` | Arduino Uno | atmega328p @ 16 MHz |
| `nano` | Arduino Nano | atmega328p @ 16 MHz |
| `pro8` | Arduino Pro 3.3 V | atmega328p @ 8 MHz |
| `mega` | Arduino Mega 2560 | atmega2560 @ 16 MHz |

* simavr has no USB device model, so the CDC/HID code of the 32u4 boards
  (Leonardo, Micro) can be built but not exercised; those boards are not in
  the list.
* simavr does not simulate the megaAVR 0-series (ATmega4809) nor ARM, so
  ArduinoCore-megaavr and ArduinoCore-samd only get the build and code size
  checks (`extras/ci/size`).
* The simulation is cycle accurate for the CPU, but peripherals are modelled
  at register level: analog/PWM waveforms, I2C devices and USART framing
  errors are not covered.
