CC = gcc
ARM_CC = arm-linux-gnueabihf-gcc
HOST_CC = C:/msys64/ucrt64/bin/gcc.exe
PYTHON = python
CFLAGS = -std=c99 -O2 -Wall -Wextra -Werror -pedantic
ARMFLAGS = -O3 -fno-math-errno -fno-trapping-math -march=armv7-a -mtune=cortex-a7 -mfpu=neon-vfpv4 -mfloat-abi=hard -fPIC -U_FORTIFY_SOURCE -D_TIME_BITS=32 -D_FILE_OFFSET_BITS=32
CORE = peq.c bs2b.c autoeq_parser.c rg_tag_parser.c config_reload.c hotkey_monitor.c custom_dsp.c chain_telemetry.c
SHIM = alsa_hook_shim.c srconv_neon.c
ARM_LIBS = -Lstubs -Wl,--no-as-needed -lpthread -ldl -lrt -Wl,--as-needed
ARM_STUBS = stubs/libpthread.so.0 stubs/libdl.so.2 stubs/librt.so.1 stubs/libm.so.6
ARM_STUB_LINKS = $(addsuffix .so,stubs/libpthread stubs/libdl stubs/librt stubs/libm)

ifneq ($(strip $(LIBSOXR_DIR)),)
ARM_SOXR_FLAGS = -DHAVE_LIBSOXR -I"$(LIBSOXR_DIR)/include"
ARM_SOXR_LIBS = "$(LIBSOXR_DIR)/lib/libsoxr.a"
ARM_SOXR_TEST_FLAGS = -DDSP_TEST_SRCONV -DDSP_TEST_SRCONV_STANDALONE
ARM_SOXR_HOOK_FLAGS = -Lstubs -lm -Wl,--exclude-libs,libsoxr.a
endif

ifneq ($(strip $(LIBSOXR_HOST_DIR)),)
HOST_SOXR_FLAGS = -DHAVE_LIBSOXR -DDSP_TEST_SRCONV -I"$(LIBSOXR_HOST_DIR)/include"
HOST_SOXR_LIBS = "$(LIBSOXR_HOST_DIR)/lib/libsoxr.a"
else ifeq ($(HOST_SOXR),1)
HOST_SOXR_FLAGS = -DHAVE_LIBSOXR -DDSP_TEST_SRCONV $(shell pkg-config --cflags soxr)
HOST_SOXR_LIBS = $(shell pkg-config --libs soxr)
endif

.PHONY: host-test linux-test armv7-hf arm-verify clean
host-test:
	"$(HOST_CC)" $(CFLAGS) $(HOST_SOXR_FLAGS) -DDSP_TEST_BT_HOOK -I. $(CORE) $(SHIM) tests/test_custom_dsp.c tests/mock_bt.c $(HOST_SOXR_LIBS) -lm -lpthread -o tests/test_custom_dsp.exe
	tests/test_custom_dsp.exe

linux-test:
	mkdir -p tests/mock
	$(CC) $(CFLAGS) -fPIC -shared tests/mock_alsa.c -Wl,-soname,libasound.so -Wl,--version-script=tests/mock_alsa.map -o tests/mock/libasound.so
	$(CC) $(CFLAGS) -fPIC -shared tests/mock_bt.c -Wl,-soname,libBtMw.so -o tests/mock/libBtMw.so
	$(CC) $(CFLAGS) $(HOST_SOXR_FLAGS) -D_GNU_SOURCE -DDSP_TEST_ALSA_HOOK -DDSP_TEST_BT_HOOK -I. $(CORE) $(SHIM) tests/test_custom_dsp.c $(HOST_SOXR_LIBS) -lm -ldl -lpthread -o tests/test_custom_dsp_host
	CUSTOM_DSP_CONFIG=/dev/null LD_LIBRARY_PATH="$$PWD/tests/mock" ./tests/test_custom_dsp_host

armv7-hf: $(ARM_STUB_LINKS)
	$(ARM_CC) $(CFLAGS) $(ARMFLAGS) -D_GNU_SOURCE -shared -Wl,-soname,libCustomDsp.so $(CORE) -Lstubs -lm $(ARM_LIBS) -o libCustomDsp.so
	$(ARM_CC) $(CFLAGS) $(ARMFLAGS) $(ARM_SOXR_FLAGS) -D_GNU_SOURCE -shared $(SHIM) $(ARM_SOXR_LIBS) $(ARM_SOXR_HOOK_FLAGS) -L. -lCustomDsp $(ARM_LIBS) -Wl,--enable-new-dtags -Wl,-rpath,'$$ORIGIN' -o libCustomDspHook.so
	$(ARM_CC) $(CFLAGS) $(ARMFLAGS) $(ARM_SOXR_FLAGS) $(ARM_SOXR_TEST_FLAGS) -D_GNU_SOURCE tests/arm_start.c tests/test_custom_dsp.c srconv_neon.c -L. -lCustomDsp $(ARM_SOXR_LIBS) -Lstubs -lm $(ARM_LIBS) -Wl,--wrap=__libc_start_main -Wl,--enable-new-dtags -Wl,-rpath,'$$ORIGIN:$$ORIGIN/..' -o tests/test_custom_dsp_arm
	$(ARM_CC) $(CFLAGS) $(ARMFLAGS) -D_GNU_SOURCE tests/arm_start.c uac2_kpatch.c -Wl,--wrap=__libc_start_main -o uac2_kpatch

stubs/libpthread.so: stubs/libpthread.so.0
stubs/libdl.so: stubs/libdl.so.2
stubs/librt.so: stubs/librt.so.1
stubs/libm.so: stubs/libm.so.6

$(ARM_STUB_LINKS):
	ln -sf $(notdir $<) $@

stubs/libpthread.so.0: stubs/libpthread_stub.c stubs/libpthread.map Makefile
stubs/libdl.so.2: stubs/libdl_stub.c stubs/libdl.map Makefile
stubs/librt.so.1: stubs/librt_stub.c stubs/librt.map Makefile
stubs/libm.so.6: stubs/libm_stub.c stubs/libm.map Makefile

$(ARM_STUBS):
	$(ARM_CC) $(CFLAGS) $(ARMFLAGS) -fno-builtin -shared -nostdlib -Wl,-soname,$(@F) -Wl,--version-script=$(patsubst %_stub.c,%.map,$<) $< -o $@

arm-verify:
	$(PYTHON) tests/verify_arm_abi.py

clean:
	$(RM) tests/test_custom_dsp.exe tests/test_custom_dsp_host tests/mock/libasound.so tests/mock/libBtMw.so tests/test_custom_dsp_arm uac2_kpatch libCustomDsp.so libCustomDspHook.so $(ARM_STUBS) $(ARM_STUB_LINKS)
