# Build arduino_sim against a simavr source tree that was built with
#   make -C $(SIMAVR)/simavr RELEASE=1
SIMAVR ?= $(HOME)/simavr
OBJ := $(firstword $(wildcard $(SIMAVR)/simavr/obj-*))

CFLAGS ?= -O2 -g -Wall -Wextra
CPPFLAGS += -I$(SIMAVR)/simavr/sim
LDLIBS += $(OBJ)/libsimavr.a -lelf -lm -lpthread

arduino_sim: arduino_sim.c usbip.c usbip.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -o $@ arduino_sim.c usbip.c $(LDLIBS)

clean:
	rm -f arduino_sim

.PHONY: clean
