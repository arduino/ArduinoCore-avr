# simavr hardware tests

On-target tests for the core, run on simulated boards with
[simavr](https://github.com/buserror/simavr), so the CI checks that things
really work (timing, serial, pins, interrupts, ADC, SPI, I2C, EEPROM, native
USB) and not only that they compile. The workflow is `.github/workflows/simavr-tests.yml`.

```
extras/ci/simavr/
├── run_tests.py                 build + run + parse, writes a CI summary
├── runner/arduino_sim.c         small simavr front end (test bench wiring)
├── runner/usbip.c               USB/IP bridge to the Linux vhci_hcd (-U)
├── libraries/ArduinoSimTest/    tiny test harness used by the sketches
└── tests/<Name>/<Name>.ino      one sketch per test group
             ├── sim.json        optional: runner arguments for this test
             └── host.py         optional: host side of a USB test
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

`"only": ["leonardo"]` restricts a test to some boards; `"usb"` and `"host"`
are described in [USB tests](#usb-tests).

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
| `-U` | plug the USB device into the Linux `vhci_hcd` (see below), runs in real time |
| `-v` | verbose simavr logging |

Exit status: 0 the sketch halted, 2 time limit reached, 3 crash, 1 usage or
setup error.

## USB tests

On the ATmega32U4 boards the runner can connect simavr's USB device
controller model to the real Linux USB stack: with `-U`, once the firmware
attaches (clears `UDCON.DETACH`) it issues a bus reset and plugs the device
into `vhci_hcd` over USB/IP, the same way dfu-util's
[`tests/usbip_dfu.py`](https://github.com/arduino/dfu-util/blob/master/tests/usbip_dfu.py)
does for its emulated DFU device. The kernel then enumerates the sketch and
binds its usual drivers (`cdc_acm`, `usbhid`), so the core's USB stack is
tested against a real host: descriptors, control requests, bulk and
interrupt endpoints. Transactions are scheduled on 1 ms frames (which also
raise SOF, used by the core to flush CDC data), and the simulation is slowed
down to real time so that the firmware and the host agree on timeouts.

A test opts in with `"usb": true` in `sim.json`; `"host": "host.py"` names
a script in the test directory that `run_tests.py` starts next to the
simulator to play the host side (e.g. talk to `/dev/ttyACM*`, read
`/dev/hidraw*`). Its exit status and output are part of the result.
`tests/USBDevice` checks enumeration, CDC line coding and data in both
directions, and HID reports.

This needs the `vhci-hcd` module (plus `cdc-acm` and `usbhid`) and root:

```sh
sudo modprobe -a vhci-hcd cdc-acm usbhid    # linux-modules-extra-$(uname -r) on Ubuntu
python3 extras/ci/simavr/run_tests.py --vendor dev --board leonardo --sudo
```

`--sudo` runs only the simulator and the host script through `sudo -n`.
Without a usable `vhci_hcd` USB tests are skipped, `--require-usb` (used in
CI) makes that a failure.

The runner works around one simavr modelling issue: `UEINTX.RWAL` ignores
which side owns the endpoint bank, so a firmware could keep writing into a
bank it already handed to the host (two HID reports merged in one packet).
Endpoints 0..4 are modelled, enough for CDC plus one HID interface.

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
`--build-only` and `--prebuilt` split building and running: e.g. build with
a toolchain that only runs elsewhere (or on another CI job), then run the
ELFs left in `--build-root`:

```sh
python3 extras/ci/simavr/run_tests.py --build-only --build-root out \
    --cli-arg=--build-property=compiler.path=/opt/avr-gcc-15/bin/
python3 extras/ci/simavr/run_tests.py --prebuilt --build-root out
```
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
| `leonardo` | Arduino Leonardo | atmega32u4 @ 16 MHz, console on `Serial1`, USB with `-U` |

* simavr does not simulate the megaAVR 0-series (ATmega4809) nor ARM, so
  ArduinoCore-megaavr and ArduinoCore-samd only get the build and code size
  checks (`extras/ci/size`).
* The simulation is cycle accurate for the CPU, but peripherals are modelled
  at register level: analog/PWM waveforms, I2C devices and USART framing
  errors are not covered.
