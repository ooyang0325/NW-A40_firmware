import hashlib
import json
import re
import shutil
import struct
import subprocess
import tempfile
import unittest
import zlib
from pathlib import Path

import patch_v221_bt_ui as m

HERE = Path(__file__).resolve().parent


class V221Tests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.ui = m.locate(m.DEFAULT, m.UI).read_bytes()
        cls.effect = m.locate(m.DEFAULT, m.EFFECT).read_bytes()
        cls.tx = m.locate(m.DEFAULT, m.TX).read_bytes()
        cls.mw = m.locate(m.DEFAULT, m.MW).read_bytes()

    def image(self, name):
        from dissect.extfs import ExtFS
        folder = "bin" if name == m.UI else "translations" if name.endswith(".qm") else "lib"
        with (m.ROOT / "optimized_v2_20/system.img").open("rb") as f:
            return ExtFS(f).get(f"/vendor/sony/{folder}/{name}").open().read()

    def test_baselines(self):
        for name, data in ((m.UI, self.ui), (m.EFFECT, self.effect), (m.TX, self.tx), (m.MW, self.mw)):
            m.check(data, name)
        self.assertEqual(m.sha(self.image(m.UI)), m.V220_UI)
        self.assertEqual(m.sha(self.image(m.SOUND)), m.V220_SOUND)
        self.assertEqual(m.sha(self.image(m.TX)), m.V220_TX)
        self.assertEqual(m.sha(self.image(m.MW)), m.V220_MW)

    def test_effect_on_and_preconditions(self):
        change = m.effect_changes(self.effect)[0]
        out = m.patch(self.effect, m.EFFECT, [change])
        self.assertEqual(len(out), len(self.effect))
        self.assertEqual(out[change.offset:change.offset+4], b"\x01\x20\x00\xbf")
        self.assertEqual(sum(a != b for a, b in zip(out, self.effect)), 4)
        with self.assertRaisesRegex(ValueError, "expected"):
            m.patch(out, m.EFFECT, [change])
        v220 = self.image(m.EFFECT)
        change = m.effect_changes(v220)[0]
        self.assertEqual(change.offset, 0x1065c)
        m.patch(v220, m.EFFECT, [change])

    def test_ldac_restore_and_stock(self):
        tx = self.image(m.TX)
        mw = self.image(m.MW)
        self.assertEqual(struct.unpack_from("<III", tx, 0x1c0f0), (1, 1, 1))
        out = m.patch(tx, m.TX, m.ldac_changes(tx, m.TX))
        self.assertEqual(struct.unpack_from("<III", out, 0x1c0f0), (1, 0, 2))
        self.assertEqual(out, self.tx)
        out = m.patch(mw, m.MW, m.ldac_changes(mw, m.MW))
        self.assertEqual(out, self.mw)
        self.assertEqual(m.ldac_changes(self.tx, m.TX), ())
        self.assertEqual(m.ldac_changes(self.mw, m.MW), ())

    def test_all_qm_labels_and_hashes(self):
        for locale, expected in m.QM_HASHES.items():
            name = f"HgrmMediaPlayerApp_{locale}.qm"
            with self.subTest(locale=locale):
                data = m.locate(m.DEFAULT, name).read_bytes()
                self.assertEqual(m.sha(data), expected)
                out, changes = m.label_patch(data, name)
                self.assertEqual(len(out), len(data))
                self.assertEqual(len(changes), 2)
                self.assertEqual(sum(a != b for a, b in zip(data, out)),
                                 sum(a != b for c in changes for a, b in zip(c.old, c.new)))
                found = [f[3][1].decode("utf-16be").rstrip() for f in m.qm_messages(out)
                         if f.get(6, (0, b""))[1] == b"230013"]
                self.assertEqual(len(found), 2)
                self.assertTrue(all("LDAC HQ" in text for text in found))
                if locale == "en_US":
                    self.assertTrue(all("990kbps" in text for text in found))
                with self.assertRaisesRegex(ValueError, "expected"):
                    m.patch(out, name, changes)

    def test_qml_fixed_slot_and_live_bindings(self):
        data = self.image(m.UI)
        out, changes = m.info_patch(data)
        self.assertEqual(len(out), len(data))
        self.assertEqual(out[:m.INFO_HEADER], data[:m.INFO_HEADER])
        self.assertEqual(out[m.INFO_END:], data[m.INFO_END:])
        size, raw_size = struct.unpack_from(">II", out, m.INFO_HEADER)
        obj = zlib.decompressobj()
        qml = obj.decompress(out[m.INFO_ZLIB:m.INFO_ZLIB + size - 4]).decode()
        self.assertTrue(obj.eof)
        self.assertEqual(len(qml.encode()), raw_size)
        self.assertFalse(obj.unused_data)
        self.assertNotIn("V221Bt", qml)
        self.assertIn('titleText: qsTr("230004")', qml)
        self.assertIn("model: base.infomation", qml)
        self.assertIn("status = item.btStatusInfo", qml)
        self.assertIn("item.output_device_id === 4", qml)
        self.assertIn("item.output_info_text_bt_audio || item.bt_quality_string", qml)
        self.assertIn('xhr.open("GET", "file:///tmp/v221_bt_info.json", true)', qml)
        self.assertIn("running: base.visible", qml)
        self.assertIn('base.liveAudio || base.audioStatus || "Idle / Not playing"', qml)
        self.assertIn("Copyright 2015-2016 Sony Corporation", qml)
        self.assertEqual(out[m.INFO_ZLIB + size - 4:m.INFO_END],
                         bytes(m.INFO_END - (m.INFO_ZLIB + size - 4)))
        with self.assertRaisesRegex(ValueError, "header changed"):
            m.info_patch(out)

    @unittest.skipUnless(shutil.which("node"), "Node.js not available")
    def test_live_audio_snapshot_and_native_fallback(self):
        js = re.search(r"^    function readStatus\(\) \{.*?^    }", m.INFO_VIEW,
                       re.M | re.S).group()
        checks = """
const assert = require("node:assert/strict");
let reading = false, liveAudio = "", audioStatus = "", connectionStatus = "";
const base = {visible: true, children: []};
const requests = [];
class XMLHttpRequest {
    open(method, url, async) { assert.equal(async, true); }
    send() { requests.push(this); }
}
function complete(value, status = 0) {
    const xhr = requests.shift();
    Object.assign(xhr, {readyState: 4, status, responseText: JSON.stringify(value)});
    xhr.onreadystatechange();
}
function packet(codec, active = true, updated_ms = Date.now()) {
    return {active, codec, updated_ms, sample_rate: 96000, channels: 2};
}
readStatus(); readStatus();
assert.equal(requests.length, 1);
complete(packet("LDAC"));
assert.equal(liveAudio, "LDAC 96.0 kHz / 2ch");
readStatus(); complete(packet("A2DP"));
assert.equal(liveAudio, "Active 96.0 kHz / 2ch");
base.children = [{output_device_id: 4, bt_quality_string: "Native codec", children: []}];
readStatus(); complete(packet("A2DP"));
assert.equal(liveAudio, "Native codec");
readStatus(); complete(packet("LDAC", false));
assert.equal(liveAudio, "Idle / Not playing");
readStatus(); complete(packet("LDAC", true, Date.now() - 6000));
assert.equal(liveAudio || audioStatus, "Native codec");
readStatus(); complete(null, 404);
assert.equal(liveAudio || audioStatus, "Native codec");
base.visible = false;
readStatus(); complete(packet("LDAC"));
assert.equal(liveAudio, "");
"""
        subprocess.run(["node", "-"], input=js + checks, text=True, check=True)

    def test_corrupt_qml_and_unknown_hash(self):
        bad = bytearray(self.ui); bad[m.INFO_ZLIB] ^= 1
        with self.assertRaises(zlib.error):
            m.info_patch(bytes(bad))
        with self.assertRaisesRegex(ValueError, "SHA-256"):
            m.check(bytes(bad), m.UI)

    def test_manifest_and_no_input_mutation(self):
        with tempfile.TemporaryDirectory(dir=HERE) as temp:
            root = Path(temp)
            src = root / "src"; src.mkdir()
            for name, data in ((m.UI, self.ui), (m.EFFECT, self.effect), (m.TX, self.tx), (m.MW, self.mw)):
                (src / name).write_bytes(data)
            for locale in m.QM_HASHES:
                name = f"HgrmMediaPlayerApp_{locale}.qm"
                (src / name).write_bytes(m.locate(m.DEFAULT, name).read_bytes())
            out = root / "out"
            result = m.run(src, out, ["bt-effect-on", "ldac-toggle", "bt-info"])
            self.assertEqual(json.loads((out / "manifest.json").read_text()), result)
            self.assertEqual(len(result["files"]), 15)
            for name, item in result["files"].items():
                self.assertEqual(m.sha((src / name).read_bytes()), item["input_sha256"])
                self.assertEqual(m.sha((out / name).read_bytes()), item["output_sha256"])

    def test_v220_image_end_to_end(self):
        with tempfile.TemporaryDirectory(dir=HERE) as temp:
            out = Path(temp) / "out"
            result = m.run(m.DEFAULT, out, ["bt-effect-on", "ldac-toggle", "bt-info"],
                           m.ROOT / "optimized_v2_20/system.img")
            self.assertEqual(len(result["files"]), 17)
            self.assertEqual(result["files"][m.TX]["output_sha256"], m.TX_BASE)
            self.assertEqual(result["files"][m.MW]["output_sha256"], m.MW_BASE)
            self.assertEqual(result["files"][m.UI]["input_sha256"], m.V220_UI)

    def test_helper_source_and_build_contract(self):
        source = (HERE / "v221_bt_plugin.cpp").read_text()
        for token in ("Q_PROPERTY(QVariantList rows", "slot(0x0c)", "slot(0x14)", "slot(0x68)",
                      "GetConnectInformation", "ServiceClientBase7ConnectEv", "qmlRegisterType"):
            if token == "GetConnectInformation":
                self.assertIn("std::vector<unsigned char>", source)
            else:
                self.assertIn(token, source)
        self.assertIn("module V221Bt", (HERE / "qmldir").read_text())
        self.assertIn("plugin v221bt", (HERE / "qmldir").read_text())
        self.assertIn("libv221bt.so", (HERE / "build_v221_bt_plugin.sh").read_text())


if __name__ == "__main__":
    unittest.main()
