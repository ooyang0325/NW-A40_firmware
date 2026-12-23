CC = gcc
ARM_CC = arm-linux-gnueabihf-gcc
HOST_CC = C:/msys64/ucrt64/bin/gcc.exe
PYTHON = python
CFLAGS = -std=c99 -O2 -Wall -Wextra -Werror -pedantic
ARMFLAGS = -O3 -fno-math-errno -fno-trapping-math -march=armv7-a -mfpu=neon-vfpv4 -mfloat-abi=hard -fPIC -U_FORTIFY_SOURCE -D_TIME_BITS=32 -D_FILE_OFFSET_BITS=32
CORE = peq.c bs2b.c autoeq_parser.c rg_tag_parser.c config_reload.c hotkey_monitor.c custom_dsp.c
SHIM = alsa_hook_shim.c srconv_neon.c
ARM_LIBS = -Lstubs -Wl,--no-as-needed -lpthread -ldl -lrt -Wl,--as-needed
ARM_STUBS = stubs/libpthread.so.0 stubs/libdl.so.2 stubs/librt.so.1
ARM_STUB_LINKS = $(addsuffix .so,stubs/libpthread stubs/libdl stubs/librt)

.PHONY: host-test linux-test armv7-hf arm-verify clean
host-test:
	"$(HOST_CC)" $(CFLAGS) -DDSP_TEST_BT_HOOK -I. $(CORE) $(SHIM) tests/test_custom_dsp.c tests/mock_bt.c -lm -lpthread -o tests/test_custom_dsp.exe
	tests/test_custom_dsp.exe

linux-test:
	mkdir -p tests/mock
	$(CC) $(CFLAGS) -fPIC -shared tests/mock_alsa.c -Wl,-soname,libasound.so -Wl,--version-script=tests/mock_alsa.map -o tests/mock/libasound.so
	$(CC) $(CFLAGS) -fPIC -shared tests/mock_bt.c -Wl,-soname,libBtMw.so -o tests/mock/libBtMw.so
	$(CC) $(CFLAGS) -D_GNU_SOURCE -DDSP_TEST_ALSA_HOOK -DDSP_TEST_BT_HOOK -I. $(CORE) $(SHIM) tests/test_custom_dsp.c -lm -ldl -lpthread -o tests/test_custom_dsp_host
	CUSTOM_DSP_CONFIG=/dev/null LD_LIBRARY_PATH="$$PWD/tests/mock" ./tests/test_custom_dsp_host

armv7-hf: $(ARM_STUB_LINKS)
	$(ARM_CC) $(CFLAGS) $(ARMFLAGS) -D_GNU_SOURCE -shared -Wl,-soname,libCustomDsp.so $(CORE) -lm $(ARM_LIBS) -o libCustomDsp.so
	$(ARM_CC) $(CFLAGS) $(ARMFLAGS) -D_GNU_SOURCE -shared $(SHIM) -L. -lCustomDsp $(ARM_LIBS) -Wl,--enable-new-dtags -Wl,-rpath,'$$ORIGIN' -o libCustomDspHook.so
	$(ARM_CC) $(CFLAGS) $(ARMFLAGS) -D_GNU_SOURCE tests/arm_start.c tests/test_custom_dsp.c srconv_neon.c -L. -lCustomDsp -lm $(ARM_LIBS) -Wl,--wrap=__libc_start_main -Wl,--enable-new-dtags -Wl,-rpath,'$$ORIGIN:$$ORIGIN/..' -o tests/test_custom_dsp_arm

stubs/libpthread.so: stubs/libpthread.so.0
stubs/libdl.so: stubs/libdl.so.2
stubs/librt.so: stubs/librt.so.1

$(ARM_STUB_LINKS):
	ln -sf $(notdir $<) $@

stubs/libpthread.so.0: stubs/libpthread_stub.c stubs/libpthread.map Makefile
stubs/libdl.so.2: stubs/libdl_stub.c stubs/libdl.map Makefile
stubs/librt.so.1: stubs/librt_stub.c stubs/librt.map Makefile

$(ARM_STUBS):
	$(ARM_CC) $(CFLAGS) $(ARMFLAGS) -shared -nostdlib -Wl,-soname,$(@F) -Wl,--version-script=$(patsubst %_stub.c,%.map,$<) $< -o $@

arm-verify:
	$(PYTHON) tests/verify_arm_abi.py

clean:
	$(RM) tests/test_custom_dsp.exe tests/test_custom_dsp_host tests/mock/libasound.so tests/mock/libBtMw.so tests/test_custom_dsp_arm libCustomDsp.so libCustomDspHook.so $(ARM_STUBS) $(ARM_STUB_LINKS)
