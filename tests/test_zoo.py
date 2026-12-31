"""Run the native zoo and stored-ZIP services against adversarial releases."""
import copy
import hashlib
import io
import json
from pathlib import Path
import subprocess
import tempfile
import unittest
import zipfile

ROOT = Path(__file__).resolve().parents[1]
HOST = ROOT / "tests/host/zoo_test"


class ZooInstallTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        subprocess.run(["make", "-C", str(ROOT / "tests/host"), "zoo_test", "zoo_test_p4", "zoo_test_s31"], check=True,
                       stdout=subprocess.PIPE, stderr=subprocess.PIPE)

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(prefix="zoo-")
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name)
        self.server = self.root / "server"
        self.server.mkdir()
        self.storage = self.root / "sd"
        self.storage.mkdir()
        self.data = b"Numerical model fixture, never executed." * 1000
        self.bundle = json.loads((ROOT / "tests/fixtures/model_bundle/raw.json").read_bytes())
        self.bundle["model"]["sha256"] = hashlib.sha256(self.data).hexdigest()
        self.bundle["assets"] = {"LICENSE": hashlib.sha256(b"fixture license").hexdigest()}
        self.bundle["license"] = {"id": "LicenseRef-Test", "file": "LICENSE"}
        self.metadata = {"schema": 1, "id": self.bundle["id"], "version": self.bundle["version"],
                         "name": "Arithmetic", "summary": "Generic named-tensor model",
                         "tasks": ["arithmetic"], "modalities": ["tensor"], "requirements": {},
                         "validation": [], "provenance": {"author": "Test", "origin": "original"}}

    def publish(self, mutate_files=None, mutate_catalog=None, extra=None):
        bundle = (json.dumps(self.bundle) + "\n").encode()
        files = {"bundle.json": bundle, "zoo.json": json.dumps(self.metadata).encode(),
                 self.bundle["model"]["file"]: self.data, "LICENSE": b"fixture license"}
        if mutate_files:
            mutate_files(files)
        buffer = io.BytesIO()
        with zipfile.ZipFile(buffer, "w", compression=zipfile.ZIP_STORED) as archive:
            for name, data in files.items():
                info = zipfile.ZipInfo(name)
                info.create_system = 3
                info.external_attr = 0o100644 << 16
                if name == extra:
                    info.external_attr = 0o120777 << 16
                archive.writestr(info, data)
        data = buffer.getvalue()
        digest = hashlib.sha256(data).hexdigest()
        entry = {key: self.bundle[key] for key in ("runtime", "inputs", "outputs", "result", "license")}
        entry.update(metadata=self.metadata, packages=["service_inference"], psram=True, status="declared",
                     bundle_sha256=hashlib.sha256(bundle).hexdigest(),
                     artifact={"file": f"models/{self.bundle['id']}/{self.bundle['version']}/{digest}.zip",
                               "sha256": digest, "bytes": len(data), "unpacked_bytes": sum(map(len, files.values()))})
        catalog = {"schema": 1, "models": [entry]}
        if mutate_catalog:
            mutate_catalog(catalog)
        (self.server / (digest + ".zip")).write_bytes(data)
        (self.server / "catalog.json").write_text(json.dumps(catalog))
        return digest

    def run_native(self, mode="normal", host=HOST):
        process = subprocess.run([str(host), str(self.storage), str(self.server), mode],
                                 text=True, capture_output=True)
        self.assertEqual(process.returncode, 0, process.stderr + process.stdout)
        return json.loads(process.stdout)

    @property
    def installation(self):
        return self.storage / "dl/zoo/models" / self.bundle["id"] / self.bundle["version"]

    def test_install_cache_reload_and_no_inference_or_script_dependency(self):
        self.publish()
        first = self.run_native()
        self.assertEqual(first["error"], 0)
        self.assertTrue(first["installed"])
        self.assertEqual((self.installation / self.bundle["model"]["file"]).read_bytes(), self.data)
        second = self.run_native()
        self.assertEqual(second["cached"], 0)
        self.assertEqual(second["error"], 0)
        self.assertFalse(list(self.installation.parent.glob("*.stage")))
        self.assertFalse(list(self.installation.parent.glob("*.old")))
        self.assertFalse(list(self.installation.parent.glob("*.zip")))

    def test_header_callbacks_with_unknown_status_accept_completed_http_200(self):
        self.publish()
        result = self.run_native()
        self.assertEqual(result["error"], 0)
        self.assertTrue(result["installed"])

    def test_irregular_borrowed_http_chunks_preserve_download_bytes(self):
        self.publish()
        result = self.run_native("fragmented")
        self.assertEqual(result["error"], 0)
        self.assertTrue(result["installed"])
        self.assertEqual((self.installation / self.bundle["model"]["file"]).read_bytes(), self.data)

    def test_corrupt_archive_preserves_existing_install(self):
        self.publish()
        self.assertEqual(self.run_native()["error"], 0)
        old = (self.installation / "bundle.json").read_bytes()
        digest = self.publish()
        (self.server / (digest + ".zip")).write_bytes(b"corrupt")
        self.assertNotEqual(self.run_native()["error"], 0)
        self.assertEqual((self.installation / "bundle.json").read_bytes(), old)

    def test_silent_manifest_write_corruption_preserves_existing_install(self):
        self.publish()
        self.assertEqual(self.run_native()["error"], 0)
        old = (self.installation / "bundle.json").read_bytes()
        self.assertNotEqual(self.run_native("extract-manifest-corruption")["error"], 0)
        self.assertEqual((self.installation / "bundle.json").read_bytes(), old)
        self.assertFalse(list(self.installation.parent.glob("*.stage")))

    def test_corrupt_model_asset_manifest_and_extra_members_are_rejected(self):
        for name in (self.bundle["model"]["file"], "LICENSE", "bundle.json", "unexpected.txt", "../outside"):
            with self.subTest(name=name):
                self.publish(mutate_files=lambda files: files.update({name: b"corrupt"}))
                self.assertNotEqual(self.run_native()["error"], 0)
                self.assertFalse(self.installation.exists())

    def test_symlink_metadata_in_archive_is_rejected(self):
        self.publish(extra="LICENSE")
        self.assertNotEqual(self.run_native()["error"], 0)
        self.assertFalse(self.installation.exists())

    def test_incompatible_releases_remain_browsable_but_are_not_installed(self):
        for field, value in (("target", "esp32p4"), ("version", "9.0.0"), ("backend", "other")):
            with self.subTest(field=field):
                self.publish(mutate_catalog=lambda c: c["models"][0]["runtime"].update({field: value}))
                result = self.run_native()
                self.assertEqual(result["count"], 1)
                self.assertNotEqual(result["error"], 0)
                self.assertFalse(self.installation.exists())
        self.publish(mutate_catalog=lambda c: c["models"][0].update(packages=["service_missing"]))
        self.assertNotEqual(self.run_native()["error"], 0)
        self.assertFalse(self.installation.exists())

    def test_p4_and_s31_accept_only_their_own_target(self):
        for target, suffix in (("esp32p4", "p4"), ("esp32s31", "s31")):
            with self.subTest(target=target):
                host = HOST.with_name("zoo_test_" + suffix)
                self.publish()
                self.assertFalse(self.run_native("refresh-only", host)["compatible"])
                self.bundle["runtime"]["target"] = target
                self.publish()
                result = self.run_native(host=host)
                self.assertTrue(result["compatible"])
                self.assertTrue(result["installed"])
                self.assertEqual(result["error"], 0)
                self.assertEqual(self.run_native("remove", host)["error"], 0)
                self.bundle["runtime"]["target"] = "esp32s3"

    def test_cancellation_low_storage_and_failed_directory_swap_preserve_old_install(self):
        self.publish()
        self.assertEqual(self.run_native()["error"], 0)
        old = (self.installation / "bundle.json").read_bytes()
        for mode in ("cancel-download", "no-space", "swap-failure", "http-error"):
            with self.subTest(mode=mode):
                self.assertNotEqual(self.run_native(mode)["error"], 0)
                self.assertEqual((self.installation / "bundle.json").read_bytes(), old)
                self.assertFalse(list(self.installation.parent.glob("*.stage")))

    def test_source_change_invalidates_cache(self):
        self.publish()
        self.assertNotEqual(self.run_native("source-change")["error"], 0)

    def test_installed_inventory_survives_missing_cache_and_network(self):
        self.publish()
        self.assertEqual(self.run_native()["error"], 0)
        (self.storage / "dl/zoo/catalog.json").unlink()
        (self.server / "catalog.json").unlink()
        result = self.run_native("offline")
        self.assertEqual(result["error"], 0)
        self.assertEqual(result["count"], 1)
        self.assertTrue(result["installed"])
        self.assertTrue(result["local_only"])
        self.assertEqual(result["target"], "esp32s3")

    def test_source_change_and_catalog_removal_preserve_installed_inventory(self):
        self.publish()
        self.assertEqual(self.run_native()["error"], 0)
        result = self.run_native("source-change")
        self.assertEqual(result["error"], 0)
        self.assertTrue(result["installed"])
        self.assertTrue(result["local_only"])
        old_id = self.bundle["id"]
        self.bundle["id"] = self.metadata["id"] = "another-model"
        self.publish()
        result = self.run_native("refresh-only")
        self.assertEqual(result["count"], 2)
        self.bundle["id"] = self.metadata["id"] = old_id

    def test_remove_offline_then_reinstall(self):
        self.publish()
        self.assertEqual(self.run_native()["error"], 0)
        cache = self.storage / "dl/zoo/catalog.json"
        cache.unlink()
        result = self.run_native("remove")
        self.assertEqual(result["error"], 0)
        self.assertEqual(result["count"], 0)
        self.assertFalse(self.installation.exists())
        self.assertEqual(self.run_native()["error"], 0)
        self.assertTrue(self.installation.exists())

    def test_failed_cancelled_or_loaded_removal_preserves_installation(self):
        self.publish()
        self.assertEqual(self.run_native()["error"], 0)
        for mode in ("remove-failure", "remove-cancel", "remove-loaded"):
            with self.subTest(mode=mode):
                result = self.run_native(mode)
                self.assertNotEqual(result["error"], 0)
                self.assertTrue(result["installed"])
                self.assertEqual((self.installation / self.bundle["model"]["file"]).read_bytes(), self.data)

    def test_invalid_receipts_manifests_and_symlinks_are_not_managed(self):
        self.publish()
        self.assertEqual(self.run_native()["error"], 0)
        receipt = self.installation / ".zoo-receipt"
        original = receipt.read_bytes()
        receipt.write_bytes(b"f" * 64)
        self.assertFalse(self.run_native("offline")["installed"])
        self.assertNotEqual(self.run_native("remove")["error"], 0)
        receipt.write_bytes(original)
        outside = self.root / "outside"
        self.installation.rename(outside)
        self.installation.symlink_to(outside, target_is_directory=True)
        self.assertFalse(self.run_native("offline")["installed"])
        self.assertNotEqual(self.run_native("remove")["error"], 0)
        self.assertTrue((outside / "bundle.json").exists())

    def test_himax_download_is_storage_only_and_catalog_v2_keeps_espdl(self):
        self.publish(mutate_catalog=lambda c: c.update(schema=2))
        self.assertEqual(self.run_native()["error"], 0)
        self.bundle["runtime"] = {"backend": "himax", "version": "sscma-v0", "target": "hx6538"}
        self.metadata["schema"] = self.bundle["schema"] = 2
        self.publish(mutate_catalog=lambda c: (c.update(schema=2), c["models"][0].update(packages=["driver_himax_hx6538", "service_pipeline"])))
        result = self.run_native()
        self.assertEqual(result["error"], 0)
        self.assertTrue(result["installed"])
        self.assertTrue(result["downloadable"])
        self.assertFalse(result["compatible"])
        self.assertEqual(result["target"], "hx6538")

    def test_cactus_download_and_provider_dependency(self):
        self.bundle.update(schema=3,
            runtime={"backend":"cactus","version":"1.0.0","target":"esp32p4","family":"whistle",
                     "abi":1,"capabilities":["transcription"]},
            inputs={"audio":{"type":"pcm-s16le","sample_rate":16000,"channels":1,"max_samples":128000}},
            outputs={"text":{"type":"utf8"},"language":{"type":"utf8"}}, result={"type":"transcription"})
        self.bundle["model"].update(file="whistle.cact",format="cact",bytes=len(self.data))
        self.publish(mutate_catalog=lambda c: (c.update(schema=2), c["models"][0].update(
            packages=["service_inference", "service_stt"], model=self.bundle["model"])))
        p4=HOST.with_name("zoo_test_p4")
        mismatch=self.run_native(host=HOST.with_name("zoo_test_s31"))
        self.assertFalse(mismatch["downloadable"])
        result=self.run_native(host=p4)
        self.assertEqual(result["error"],0)
        self.assertTrue(result["installed"] and result["downloadable"])
        self.assertFalse(result["compatible"])
        installed=self.storage / "modules/libraries/cactus.elf"
        installed.parent.mkdir(parents=True)
        installed.write_bytes(b"library fixture")
        result=self.run_native(host=p4)
        self.assertTrue(result["compatible"])
        self.assertEqual((self.installation / "whistle.cact").read_bytes(), self.data)

    def test_catalog_backup_is_recovered_after_interrupted_swap(self):
        self.publish()
        self.assertEqual(self.run_native("refresh-only")["error"], 0)
        cache = self.storage / "dl/zoo/catalog.json"
        cache.rename(cache.parent / ".catalog.old")
        (self.server / "catalog.json").write_text("invalid")
        result = self.run_native("refresh-only")
        self.assertEqual(result["cached"], 0)
        self.assertNotEqual(result["error"], 0)
        self.assertTrue(cache.exists())

    def test_invalid_refresh_keeps_cached_catalog_and_duplicate_identity_is_rejected(self):
        self.publish()
        self.assertEqual(self.run_native("refresh-only")["error"], 0)
        cached = (self.storage / "dl/zoo/catalog.json").read_bytes()
        self.publish(mutate_catalog=lambda c: c["models"].append(copy.deepcopy(c["models"][0])))
        result = self.run_native("refresh-only")
        self.assertNotEqual(result["error"], 0)
        self.assertEqual(result["count"], 1)
        self.assertEqual((self.storage / "dl/zoo/catalog.json").read_bytes(), cached)
        (self.server / "catalog.json").write_text('{"schema":1,"schema":1,"models":[]}')
        self.assertNotEqual(self.run_native("refresh-only")["error"], 0)
        self.assertEqual((self.storage / "dl/zoo/catalog.json").read_bytes(), cached)

    def test_catalog_larger_than_storage_write_limit_is_cached(self):
        def large(catalog):
            for i in range(100):
                e = copy.deepcopy(catalog["models"][0])
                e["metadata"]["id"] = "model-" + str(i)
                e["artifact"]["file"] = "models/" + e["metadata"]["id"] + "/1.0.0/" + e["artifact"]["sha256"] + ".zip"
                catalog["models"].append(e)
        self.publish(mutate_catalog=large)
        self.assertGreater((self.server / "catalog.json").stat().st_size, 65536)
        self.assertEqual(self.run_native("refresh-only")["error"], 0)
        result = self.run_native("refresh-budget")
        self.assertEqual(result["cached"], 0)
        self.assertEqual(result["error"], 0)
        self.assertEqual(result["count"], 101)
        result = self.run_native("install-budget")
        self.assertEqual(result["error"], 0)
        self.assertEqual(result["count"], 101)
        self.assertTrue(result["installed"])

    def test_trailing_data_and_nested_duplicate_keys_preserve_cache(self):
        self.publish()
        self.assertEqual(self.run_native("refresh-only")["error"], 0)
        cache = self.storage / "dl/zoo/catalog.json"
        valid = (self.server / "catalog.json").read_text()
        original = cache.read_bytes()
        for invalid in (valid + " {}", valid + " garbage",
                        valid.replace('"schema": 1', '"schema": 1, "schema": 1', 1),
                        valid.replace('"target": "esp32s3"',
                                      '"target": "esp32s3", "target": "esp32s3"', 1)):
            with self.subTest(invalid=invalid[-40:]):
                (self.server / "catalog.json").write_text(invalid)
                self.assertNotEqual(self.run_native("refresh-only")["error"], 0)
                self.assertEqual(cache.read_bytes(), original)


if __name__ == "__main__":
    unittest.main()
