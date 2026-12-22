import hashlib
import json
import tempfile
import unittest
from pathlib import Path

import patch_m1_bt_dsp as m


HERE = Path(__file__).resolve().parent


def digest(data):
    return hashlib.sha256(data).hexdigest()


class PatchTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.originals = {n: m.locate(m.DEFAULT_ROOT, n).read_bytes() for n in m.BASE}

    def test_baseline_hashes_and_elf(self):
        for name, data in self.originals.items():
            with self.subTest(name=name):
                self.assertEqual(digest(data), m.BASE[name])
                m.check(data, name)
                m.elf(data)

    def test_all_offsets_exact_and_no_size_change(self):
        for flag, files in m.PATCHES.items():
            for name, changes in files.items():
                with self.subTest(flag=flag, name=name):
                    data = self.originals[name]
                    output = m.patch(data, name, changes)
                    self.assertEqual(len(output), len(data))
                    m.elf(output)
                    for change in changes:
                        self.assertEqual(data[change.offset:change.offset+len(change.old)], change.old)
                        self.assertEqual(output[change.offset:change.offset+len(change.new)], change.new)
                    for pos in range(len(data)):
                        if not any(x.offset <= pos < x.offset + len(x.old) for x in changes):
                            if data[pos] != output[pos]:
                                self.fail(f"unexpected mutation at {pos:x}")

    def test_v211_composition(self):
        data = self.originals[m.SOUND]
        v211 = m.patch(data, m.SOUND, m.V211)
        self.assertEqual(digest(v211), m.V211_HASH)
        m.check(v211, m.SOUND)
        combined = m.patch(v211, m.SOUND, m.PATCHES["bt-dsp"][m.SOUND])
        for item in m.V211:
            self.assertEqual(combined[item.offset:item.offset+len(item.new)], item.new)
        self.assertNotEqual(combined, data)

    def test_idempotency_rejected(self):
        for flag, files in m.PATCHES.items():
            for name, changes in files.items():
                with self.subTest(flag=flag, name=name):
                    data = self.originals[name]
                    patched = m.patch(data, name, changes)
                    with self.assertRaisesRegex(ValueError, "already patched"):
                        m.patch(patched, name, changes)

    def test_unexpected_bytes_fail(self):
        for flag, files in m.PATCHES.items():
            for name, changes in files.items():
                for change in changes:
                    with self.subTest(flag=flag, name=name, offset=change.offset):
                        data = bytearray(self.originals[name])
                        data[change.offset] ^= 0xff
                        with self.assertRaisesRegex(ValueError, "expected"):
                            m.patch(bytes(data), name, changes)

    def test_bad_elf_and_hash(self):
        with self.assertRaisesRegex(ValueError, "ELF"):
            m.elf(b"not an elf")
        data = bytearray(self.originals[m.TX])
        data[-1] ^= 1
        with self.assertRaisesRegex(ValueError, "SHA-256"):
            m.check(data, m.TX)

    def test_branches_and_aac_instruction_encoding(self):
        from capstone import Cs, CS_ARCH_ARM, CS_MODE_THUMB
        md = Cs(CS_ARCH_ARM, CS_MODE_THUMB)
        for offset, target in ((0x1182aa, 0x118322), (0x1236a0, 0x12370e)):
            change = next(x for x in m.PATCHES["bt-dsp"][m.SOUND] if x.offset == offset)
            ins = next(md.disasm(change.new, offset))
            self.assertEqual((ins.mnemonic, ins.op_str), ("b", f"#0x{target:x}"))
        aac = m.PATCHES["aac-hq"][m.AAC][0]
        ins = list(md.disasm(aac.new, aac.offset))
        self.assertEqual([(i.mnemonic, i.op_str) for i in ins],
                         [("movw", "r0, #0xe800"), ("movt", "r0, #3"), ("str", "r0, [r4, #0x10]")])

    def test_selective_manifest_and_inputs_unchanged(self):
        with tempfile.TemporaryDirectory(dir=HERE) as temp:
            root = Path(temp)
            src = root / "src"
            src.mkdir()
            for name, data in self.originals.items():
                (src / name).write_bytes(data)
            out = root / "out"
            manifest = m.run(src, out, ["sbc-xq", "ldac-hq"])
            self.assertEqual(set(manifest["files"]), {m.TX, m.MW})
            self.assertEqual(json.loads((out / "manifest.json").read_text()), manifest)
            for name, item in manifest["files"].items():
                self.assertEqual(digest((src / name).read_bytes()), m.BASE[name])
                self.assertEqual(digest((out / name).read_bytes()), item["output_sha256"])
            self.assertFalse((out / m.SOUND).exists())
            self.assertFalse((out / m.AAC).exists())


if __name__ == "__main__":
    unittest.main()
