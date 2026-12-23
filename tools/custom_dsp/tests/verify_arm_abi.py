import re
import sys
from pathlib import Path

from elftools.elf.elffile import ELFFile


ROOT = Path(__file__).resolve().parent.parent
FILES = ("libCustomDsp.so", "libCustomDspHook.so", "tests/test_custom_dsp_arm")
LOGWRAPPER = "../logwrapper/logwrapper"
ALLOWED = {"GLIBC_2.4"}
LEGACY_OWNERS = {
    "pthread_mutex_init": "libpthread.so.0",
    "pthread_mutex_destroy": "libpthread.so.0",
    "pthread_mutex_lock": "libpthread.so.0",
    "pthread_mutex_unlock": "libpthread.so.0",
    "pthread_create": "libpthread.so.0",
    "pthread_detach": "libpthread.so.0",
    "pthread_join": "libpthread.so.0",
    "pthread_once": "libpthread.so.0",
    "pthread_self": "libpthread.so.0",
    "pthread_setschedparam": "libpthread.so.0",
    "dlopen": "libdl.so.2",
    "dlsym": "libdl.so.2",
    "dlvsym": "libdl.so.2",
    "dlclose": "libdl.so.2",
    "dlerror": "libdl.so.2",
    "clock_gettime": "librt.so.1",
}


def verify(relative):
    path = ROOT / relative
    with path.open("rb") as stream:
        elf = ELFFile(stream)
        if elf.elfclass != 32 or elf["e_machine"] != "EM_ARM":
            raise ValueError(f"{relative}: not ARM ELF32")
        if relative == LOGWRAPPER:
            if elf["e_type"] != "ET_EXEC":
                raise ValueError(f"{relative}: expected static ET_EXEC, got {elf['e_type']}")
            for seg in elf.iter_segments():
                if seg["p_type"] in ("PT_INTERP", "PT_DYNAMIC"):
                    raise ValueError(f"{relative}: unexpected {seg['p_type']} segment")
            if (elf.get_section_by_name(".dynamic") is not None
                    or elf.get_section_by_name(".interp") is not None):
                raise ValueError(f"{relative}: unexpected .dynamic or .interp section")
            print(f"{relative}: static ARM ELF32 (no PT_INTERP, no .dynamic)")
            return
        versions = {}
        owners = {}
        section = elf.get_section_by_name(".gnu.version_r")
        if section is None:
            raise ValueError(f"{relative}: missing .gnu.version_r")
        for library, entries in section.iter_versions():
            names = versions.setdefault(library.name, [])
            for entry in entries:
                if entry.name not in ALLOWED and not re.fullmatch(r"GCC_[A-Za-z0-9_.]+", entry.name):
                    raise ValueError(f"{relative}: {library.name} requires {entry.name}")
                names.append(entry.name)
                owners[entry["vna_other"] & 0x7fff] = library.name, entry.name
        if not versions:
            raise ValueError(f"{relative}: empty .gnu.version_r")
        symbols = elf.get_section_by_name(".dynsym")
        symbol_versions = elf.get_section_by_name(".gnu.version")
        dynamic = elf.get_section_by_name(".dynamic")
        if symbols is None or symbol_versions is None or dynamic is None:
            raise ValueError(f"{relative}: missing .dynsym, .gnu.version, or .dynamic")
        needed = {tag.needed for tag in dynamic.iter_tags("DT_NEEDED")}
        if relative == LOGWRAPPER:
            allowed_libs = {"libc.so.6", "ld-linux-armhf.so.3"}
            if ("libc.so.6" not in needed
                    or not needed <= allowed_libs
                    or not set(versions) <= allowed_libs
                    or any(set(names) != {"GLIBC_2.4"} for names in versions.values())):
                raise ValueError(
                    f"{relative}: expected only libc.so.6 (and optional ld-linux-armhf.so.3) with GLIBC_2.4; "
                    f"got needed={sorted(needed)} versions={versions}"
                )
            for tag in dynamic.iter_tags():
                if (tag.entry.d_tag == "DT_BIND_NOW"
                        or tag.entry.d_tag == "DT_FLAGS" and tag.entry.d_val & 8
                        or tag.entry.d_tag == "DT_FLAGS_1" and tag.entry.d_val & 1):
                    raise ValueError(f"{relative}: unexpected BIND_NOW")
        if relative == "libCustomDspHook.so":
            exported = {
                symbol.name for symbol in symbols.iter_symbols()
                if symbol["st_shndx"] != "SHN_UNDEF"
                and symbol["st_info"]["bind"] == "STB_GLOBAL"
                and symbol["st_other"]["visibility"] == "STV_DEFAULT"
            }
            hooks = {
                "snd_pcm_writei", "BtMwAvSrcRequestSetSoundStatus", "BtMwAvSrcRequestSendData",
                "_ZN2bt26BtAvSrcComponentIfReceiver17NotifySoundStatusE15btmw_av_codec_tj17btmw_av_channel_tb",
                "_ZN3pst8services5sound16SoundServiceImpl9SetParamsERKNSt3__112basic_stringIcNS3_11char_traitsIcEENS3_9allocatorIcEEEE",
                "_ZN3pst8services5sound16SoundServiceImpl15SetParamsFilterERKNSt3__112basic_stringIcNS3_11char_traitsIcEENS3_9allocatorIcEEEE",
                "_ZN3pst8services5sound7profile21SoundServiceParamsDmp9SetParamsERKNSt3__112basic_stringIcNS4_11char_traitsIcEENS4_9allocatorIcEEEE",
                "_ZN3pst8services5sound17FilterChainMgrDmp9SetParamsERKNSt3__112basic_stringIcNS3_11char_traitsIcEENS3_9allocatorIcEEEE",
                "_ZN3pst8services5sound6mobile11FilterChain8SetParamERKNSt3__112basic_stringIcNS4_11char_traitsIcEENS4_9allocatorIcEEEE",
                "_ZN3pst8services5sound6mobile8Eq10band14LoadGainConfigERKNSt3__15arrayINS_9dmpconfig3KeyELj10EEERNS5_IiLj10EEE",
                "_ZN3pst8services5sound6mobile8Eq10band14SetEffectParamERKNSt3__15arrayIiLj10EEEjRKNS2_16Eq10bandVolTableERKNS1_10TrackParamEP22HQEQ_10bandEQ_Config_tj",
                "_ZN3pst8services5sound6mobile8Eq10band14UpdateProcCondEbb",
                "_ZN3pst8services8funcarch7connmgr14ConnMgrService20SetDeviceHandleRulesERNS1_17DeviceHandleRulesE",
                "EffectSetParamHQEQ_10bandEQ",
                "SRConv_RateConvert",
            }
            if not hooks <= exported:
                raise ValueError(f"{relative}: missing hook exports: {', '.join(sorted(hooks - exported))}")
            if "libBtMw.so" in needed:
                raise ValueError(f"{relative}: libBtMw.so must be resolved at runtime")
            if any(name.startswith(("libsoxr.so", "libgomp.so")) for name in needed):
                raise ValueError(f"{relative}: libsoxr must be static and built without OpenMP")
        for index, symbol in enumerate(symbols.iter_symbols()):
            if symbol["st_shndx"] != "SHN_UNDEF":
                continue
            owner = LEGACY_OWNERS.get(symbol.name)
            if owner is None:
                if symbol.name.startswith("pthread_"):
                    raise ValueError(f"{relative}: no expected legacy provider for {symbol.name}")
                continue
            version_index = symbol_versions.get_symbol(index)["ndx"]
            actual = owners.get(version_index & 0x7fff) if isinstance(version_index, int) else None
            if actual != (owner, "GLIBC_2.4") or owner not in needed:
                binding = f"{actual[0]}@{actual[1]}" if actual else "no versioned provider"
                raise ValueError(
                    f"{relative}: {symbol.name} is bound to {binding}; "
                    f"expected dependency {owner}@GLIBC_2.4"
                )
        if relative == "tests/test_custom_dsp_arm" and "libCustomDsp.so" not in needed:
            raise ValueError(f"{relative}: not linked against libCustomDsp.so")
        print(f"{relative}: " + ", ".join(f"{lib}={','.join(names)}" for lib, names in versions.items()))


if __name__ == "__main__":
    try:
        for filename in sys.argv[1:] or FILES:
            verify(filename)
    except (OSError, ValueError) as error:
        print(error, file=sys.stderr)
        raise SystemExit(1)
