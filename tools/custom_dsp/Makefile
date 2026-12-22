CC = gcc
ARM_CC = arm-linux-gnueabihf-gcc
HOST_CC = C:/msys64/ucrt64/bin/gcc.exe
PYTHON = python
CFLAGS = -std=c99 -O2 -Wall -Wextra -Werror -pedantic
ARMFLAGS = -march=armv7-a -mfpu=neon-vfpv4 -mfloat-abi=hard -fPIC -U_FORTIFY_SOURCE -D_TIME_BITS=32 -D_FILE_OFFSET_BITS=32
CORE = peq.c bs2b.c autoeq_parser.c rg_tag_parser.c config_reload.c hotkey_monitor.c custom_dsp.c
SHIM = alsa_hook_shim.c
ARM_LIBS = -Wl,--no-as-needed -lpthread -lrt -ldl -l:libpthread.so.0 -l:librt.so.1 -l:libdl.so.2 -Wl,--as-needed

.PHONY: host-test armv7-hf arm-verify clean
host-test:
	"$(HOST_CC)" $(CFLAGS) -I. $(CORE) $(SHIM) tests/test_custom_dsp.c -lm -o tests/test_custom_dsp.exe
	tests/test_custom_dsp.exe

armv7-hf:
	$(ARM_CC) $(CFLAGS) $(ARMFLAGS) -D_GNU_SOURCE -shared -Wl,-soname,libCustomDsp.so $(CORE) -lm $(ARM_LIBS) -o libCustomDsp.so
	$(ARM_CC) $(CFLAGS) $(ARMFLAGS) -D_GNU_SOURCE -shared $(SHIM) -L. -lCustomDsp $(ARM_LIBS) -Wl,--enable-new-dtags -Wl,-rpath,'$$ORIGIN' -o libCustomDspHook.so
	$(ARM_CC) $(CFLAGS) $(ARMFLAGS) -D_GNU_SOURCE tests/arm_start.c tests/test_custom_dsp.c -L. -lCustomDsp -lm $(ARM_LIBS) -Wl,--wrap=__libc_start_main -Wl,--enable-new-dtags -Wl,-rpath,'$$ORIGIN:$$ORIGIN/..' -o tests/test_custom_dsp_arm

arm-verify:
	$(PYTHON) tests/verify_arm_abi.py

clean:
	$(RM) tests/test_custom_dsp.exe tests/test_custom_dsp_arm libCustomDsp.so libCustomDspHook.so
