"""Stream Sony's publicly listed GPL tarballs; print selected source metadata."""

import argparse
import hashlib
import json
import re
import tarfile
from urllib.request import urlopen


MODELS = ("NW-ZX300", "NW-A57", "NW-WM1Z")
BASE = "https://prodgpl.blob.core.windows.net/download/Audio"
BOARD = re.compile(r"(?:arch/arm/(?:mach-mt8590/[^/]+\.c|configs/BBDMP[235][^/]*))$")
DRIVERS = re.compile(
    r"(?:^|/)(?:mali_utgard_uk_types\.h|mali_utgard_ioctl\.h|mali_kernel_linux\.c|"
    r"mali_kernel_core\.c|cxd3778gf\.c|cxd3778gf_dnc[^/]*\.c|mt8590-dsdenc\.c|"
    r"bq24262_config\.h|"
    r"(?:[^/]*bq24262[^/]*|stp_chrdev_bt|stp_chrdev_wmt|wmt_chrdev|wmt_detect|"
    r"tz_client|kree|mt_usb|icx_nvp_emmc|icx_usbscsi|icx_nvp_wrapper|"
    r"icx_audio|icx_power|f_audio|f_audio_source|f_audio_func|f_uac[12])\.c)$"
)


class DigestingReader:
    def __init__(self, stream):
        self.stream = stream
        self.hash = hashlib.sha256()
        self.size = 0

    def read(self, length):
        data = self.stream.read(length)
        self.hash.update(data)
        self.size += len(data)
        return data


def audit(model):
    url = f"{BASE}/{model}/linux-kernel-3.10.26.tar.gz"
    out = {"url": url, "paths": [], "facts": []}
    with urlopen(url, timeout=60) as response:
        reader = DigestingReader(response)
        with tarfile.open(fileobj=reader, mode="r|gz") as archive:
            for entry in archive:
                path = entry.name.removeprefix("./")
                if not entry.isfile():
                    continue
                if (BOARD.fullmatch(path) or DRIVERS.search(path)
                        or path == "drivers/usb/gadget/android.c"):
                    out["paths"].append(path)
                mali = path.startswith("drivers/gpu/mali/mt8590/") and path.endswith(
                    ("mali_utgard_uk_types.h", "mali_utgard_ioctl.h", "mali_kernel_linux.c")
                )
                board = BOARD.fullmatch(path) and path.endswith(".c")
                gadget = path == "drivers/usb/gadget/android.c"
                if not (mali or board or gadget):
                    continue
                for no, line in enumerate(archive.extractfile(entry), 1):
                    if mali:
                        if version := re.search(rb"#define\s+_MALI_API_VERSION\s+(\d+)", line):
                            fact, value = "mali_api_version", int(version[1])
                        elif request := re.search(
                            rb"#define\s+(MALI_IOC_GET_API_VERSION(?:_V2)?)\s+"
                            rb"(_IO\w*)\(\s*(\w+)\s*,\s*(\w+)\s*,\s*([\w *]+)\)", line
                        ):
                            fact, value = "mali_ioctl_fields", [part.decode() for part in request.groups()]
                        elif request := re.search(rb"\b(MALI_IOC_GET_API_VERSION(?:_V2)?)\s*[:_ ]", line):
                            fact, value = "mali_ioctl_version_symbol", request[1].decode()
                        else:
                            continue
                    elif board:
                        match = re.search(rb"^\s*MACHINE_START\(\s*(\w+)", line)
                        if not match:
                            continue
                        fact, value = "machine_start", match[1].decode()
                    else:
                        match = re.search(rb'\.name\s*=\s*"(audio_func|audio_source|uac[12]?)"', line)
                        if not match:
                            continue
                        fact, value = "android_gadget_function", match[1].decode()
                    out["facts"].append({"path": path, "line": no, "fact": fact, "value": value})
        while reader.read(1024 * 1024):
            pass
        declared_size = response.headers.get("Content-Length")
        if declared_size is not None and int(declared_size) != reader.size:
            raise ValueError(f"{model}: expected {declared_size} compressed bytes; read {reader.size}")
        out["bytes"] = reader.size
        out["sha256"] = reader.hash.hexdigest()
    return out


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("models", nargs="*", metavar="MODEL", help=f"one of {', '.join(MODELS)}")
    args = parser.parse_args()
    if invalid := set(args.models).difference(MODELS):
        parser.error(f"unknown model(s): {', '.join(sorted(invalid))}")
    print(json.dumps({model: audit(model) for model in args.models or MODELS}, indent=2))
