CC = gcc
ARM_CC = arm-linux-gnueabihf-gcc
HOST_CC = C:/msys64/ucrt64/bin/gcc.exe
C99 = -std=c99 -Wall -Wextra -Werror -pedantic
ARM_FLAGS = -O3 -mcpu=cortex-a7 -mfpu=neon-vfpv4 -mfloat-abi=hard -fPIC -U_FORTIFY_SOURCE -D_TIME_BITS=32 -D_FILE_OFFSET_BITS=32
LINUX_FLAGS = -O2 -D_GNU_SOURCE -U_FORTIFY_SOURCE
CORE = flac_synth.c ogg_opus_decoder.c ogg_opus_vfs_shim.c
SYNTH_TEST = flac_synth.c tests/test_ogg_opus_vfs.c
STUBS = ../custom_dsp/stubs
STUB_NAMES = libpthread.so.0 libdl.so.2 librt.so.1 libm.so.6
ARM_LIBS = -L$(STUBS) -Wl,--no-as-needed $(addprefix -l:,$(STUB_NAMES)) -Wl,--as-needed
ARM_INCLUDES = -isystem "$(CODECS_DIR)/include" -isystem "$(CODECS_DIR)/include/opus"
archives = $(foreach name,$(2),"$(1)/lib/lib$(name).a")
DECODE = opusfile opus vorbisfile vorbis ogg
ENCODE = vorbisenc opus vorbis ogg
HOST_PKGS = opusfile vorbisfile vorbisenc vorbis opus ogg

ifneq ($(strip $(CODECS_HOST_DIR)),)
HOST_AVAILABLE = yes
HOST_INCLUDES = -isystem "$(CODECS_HOST_DIR)/include" -isystem "$(CODECS_HOST_DIR)/include/opus"
HOST_DECODE = $(call archives,$(CODECS_HOST_DIR),$(DECODE))
HOST_ENCODE = $(call archives,$(CODECS_HOST_DIR),$(ENCODE))
else
HOST_AVAILABLE = $(shell pkg-config --exists $(HOST_PKGS) 2>/dev/null && echo yes)
HOST_INCLUDES = $(shell pkg-config --cflags $(HOST_PKGS) 2>/dev/null)
HOST_DECODE = $(shell pkg-config --libs opusfile vorbisfile vorbis opus ogg 2>/dev/null)
HOST_ENCODE = $(shell pkg-config --libs vorbisenc vorbis opus ogg 2>/dev/null)
endif

.PHONY: armv7-hf host-test linux-test linux-integration clean
armv7-hf:
	test -n "$(CODECS_DIR)"
	$(MAKE) -C ../custom_dsp $(addprefix stubs/,$(STUB_NAMES))
	$(ARM_CC) $(C99) $(ARM_FLAGS) -D_GNU_SOURCE $(ARM_INCLUDES) -fvisibility=hidden \
		-shared -Wl,-soname,libOggOpusVfs.so -Wl,-z,defs -Wl,--exclude-libs,ALL \
		$(CORE) $(call archives,$(CODECS_DIR),$(DECODE)) $(ARM_LIBS) -o libOggOpusVfs.so
	$(ARM_CC) $(C99) $(ARM_FLAGS) -D_GNU_SOURCE -DVFS_INTEGRATION_TEST -I. $(ARM_INCLUDES) \
		$(SYNTH_TEST) ../custom_dsp/tests/arm_start.c $(call archives,$(CODECS_DIR),$(ENCODE)) \
		$(ARM_LIBS) -Wl,--wrap=__libc_start_main -o tests/test_ogg_opus_vfs_arm

ifeq ($(OS),Windows_NT)
host-test:
	"$(HOST_CC)" $(C99) -O2 -DVFS_HOST_SYNTH_TEST -I. $(SYNTH_TEST) -lm -o tests/test_flac_synth.exe
	tests/test_flac_synth.exe
else
host-test: linux-test
endif

linux-test:
	$(CC) $(C99) -O2 -DVFS_HOST_SYNTH_TEST -I. $(SYNTH_TEST) -lm -o tests/test_flac_synth
	./tests/test_flac_synth
ifeq ($(HOST_AVAILABLE),yes)
	$(MAKE) linux-integration
else
	@echo 'Host codec development libraries unavailable; ran FLAC synthesizer tests only'
endif

linux-integration:
	$(CC) $(C99) $(LINUX_FLAGS) $(HOST_INCLUDES) -fPIC -fvisibility=hidden -shared \
		-Wl,-z,defs -Wl,--exclude-libs,ALL $(CORE) $(HOST_DECODE) -lm -ldl -pthread -o tests/libOggOpusVfs.so
	$(CC) $(C99) $(LINUX_FLAGS) $(HOST_INCLUDES) -DVFS_INTEGRATION_TEST -I. $(SYNTH_TEST) \
		$(HOST_ENCODE) -lm -ldl -o tests/PlayerService
	@work="$$PWD/.vfs-host.$$$$"; report=/tmp/custom_dsp_vfs_codec.json; \
		if [ -e "$$report" ] || [ -L "$$report" ]; then \
			echo "$$report already exists; run in a clean container" >&2; exit 1; \
		fi; \
		(umask 077; mkdir "$$work") && \
		trap 'rm -rf -- "$$work"; rm -f -- "$$report"' EXIT && \
		cd "$$work" && \
		CUSTOM_DSP_CONFIG="$$work/custom_dsp.ini" LD_PRELOAD="$$OLDPWD/tests/libOggOpusVfs.so" \
			"$$OLDPWD/tests/PlayerService"

clean:
	$(RM) libOggOpusVfs.so tests/libOggOpusVfs.so tests/PlayerService \
		tests/test_flac_synth tests/test_flac_synth.exe tests/test_ogg_opus_vfs_arm
