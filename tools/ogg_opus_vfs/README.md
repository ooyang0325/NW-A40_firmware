# Virtual FLAC VFS

The preload library presents Ogg Opus and Ogg Vorbis as seekable 24-bit FLAC
to `MediaStoreService` and `PlayerService`. It also recognizes those service
arguments when launched by `hagodaemon.real`. It leaves the source files
unchanged. A real file with the same `.flac` name takes precedence.

The shim supports `.opus`, `.ogg`, and `.oga` sources. It preserves comments
and embeds the first `METADATA_BLOCK_PICTURE` (up to 4 MiB decoded). Direct
frame offset calculation and an LRU metadata cache keep scanning and stat
calls from decoding audio. Vorbis chains that change sample rate cannot be
represented by one FLAC stream and are not virtualized.

Set `opus_ogg=0` in the Custom DSP config to disable new virtual opens and
directory entries. The global and media-player kill switches apply as well.
Already-open handles remain usable. This is a read-only interposer for the
listed file APIs, not a mounted filesystem; operations such as `mmap` and
descriptor duplication do not expose the virtual audio.

From the repository root on Linux:

```sh
bash tools/ci/build_armv7_codecs.sh "$HOME/.cache/ogg-opus-vorbis-armv7hf"
make -C tools/ogg_opus_vfs armv7-hf CODECS_DIR="$HOME/.cache/ogg-opus-vorbis-armv7hf"
python3 tools/custom_dsp/tests/verify_arm_abi.py ../ogg_opus_vfs/libOggOpusVfs.so \
    ../ogg_opus_vfs/tests/test_ogg_opus_vfs_arm
make -C tools/ogg_opus_vfs linux-test
```

`linux-test` runs the C99 synthesizer tests and, when codec development
libraries are available via `pkg-config` or `CODECS_HOST_DIR`, the preload
integration tests. On Windows, `mingw32-make -C tools/ogg_opus_vfs host-test`
uses the MSYS2 UCRT compiler and does not require the codec libraries.
