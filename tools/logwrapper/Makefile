CC ?= gcc
ARM_CC ?= arm-linux-gnueabihf-gcc

CFLAGS_COMMON = -std=c99 -Wall -Wextra -Werror -pedantic
CFLAGS_ARM = -mcpu=cortex-a7 -mfloat-abi=hard -Os $(CFLAGS_COMMON) \
             -U_FORTIFY_SOURCE -D_TIME_BITS=32 -D_FILE_OFFSET_BITS=32
LDFLAGS_ARM = -static-libgcc -Wl,--as-needed,-z,lazy,--wrap=__libc_start_main

TARGET = logwrapper
TEST_BIN = test_logwrapper

ifeq ($(OS),Windows_NT)
  EXE_EXT = .exe
else
  EXE_EXT =
endif

.PHONY: all host-test armv7-hf clean

all: host-test

host-test:
	$(CC) $(CFLAGS_COMMON) -DLOGWRAPPER_HOST_TEST -I. -o $(TEST_BIN)$(EXE_EXT) tests/test_logwrapper.c
	./$(TEST_BIN)$(EXE_EXT)

armv7-hf:
	$(ARM_CC) $(CFLAGS_ARM) $(LDFLAGS_ARM) -o $(TARGET) logwrapper.c ../custom_dsp/tests/arm_start.c

clean:
	rm -f $(TARGET) $(TEST_BIN) $(TEST_BIN).exe
