import re
import sys
from pathlib import Path

from elftools.elf.elffile import ELFFile


ROOT = Path(__file__).resolve().parent.parent
FILES = ("libCustomDsp.so", "libCustomDspHook.so", "tests/test_custom_dsp_arm")
ALLOWED = {"GLIBC_2.4", "GLIBC_2.7", "GLIBC_2.15"}


def verify(relative):
    path = ROOT / relative
    with path.open("rb") as stream:
        elf = ELFFile(stream)
        if elf.elfclass != 32 or elf["e_machine"] != "EM_ARM":
            raise ValueError(f"{relative}: not ARM ELF32")
        versions = {}
        section = elf.get_section_by_name(".gnu.version_r")
        if section is None:
            raise ValueError(f"{relative}: missing .gnu.version_r")
        for library, entries in section.iter_versions():
            names = [entry.name for entry in entries]
            versions[library.name] = names
            for name in names:
                if name not in ALLOWED and not re.fullmatch(r"GCC_[A-Za-z0-9_.]+", name):
                    raise ValueError(f"{relative}: {library.name} requires {name}")
        if not versions:
            raise ValueError(f"{relative}: empty .gnu.version_r")
        if relative == "tests/test_custom_dsp_arm":
            dynamic = elf.get_section_by_name(".dynamic")
            if dynamic is None or "libCustomDsp.so" not in [
                tag.needed for tag in dynamic.iter_tags("DT_NEEDED")
            ]:
                raise ValueError(f"{relative}: not linked against libCustomDsp.so")
        print(f"{relative}: " + ", ".join(f"{lib}={','.join(names)}" for lib, names in versions.items()))


if __name__ == "__main__":
    try:
        for filename in FILES:
            verify(filename)
    except (OSError, ValueError) as error:
        print(error, file=sys.stderr)
        raise SystemExit(1)
