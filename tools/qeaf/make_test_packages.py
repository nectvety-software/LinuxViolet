"""Build the arm64 hello package set used to verify qeaf-run on the phone.

Produces under tools/qeaf/test/:
    app/            extracted app directory (manifest + native/arm64/app.qen)
    hello.qeapp     the application package
    hello.vqea      the distribution container (payload + SIGNATURE)
    hello.vqea-run  self-extracting single file (qeaf-run + tar.gz payload)
"""

import hashlib
import importlib.util
import json
import os
import shutil
import subprocess
import sys
import zipfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
TEST = HERE / "test"
APP = TEST / "app"
ENGINE = Path(os.environ.get("VQEAFENGINE",
                            "/mnt/d/desktop-webapps/VQEAFEngine"))
TEMPLATE = ENGINE / "template_qeapp_native"
# The container is signed by the real SDK signer/writer (vqea.sign_entries).
# A hand-written
# SIGNATURE (the old 64 zeroes) is rejected by `vqea.py validate`.
VQEA_CLI = ENGINE / "sdk" / "cli" / "vqea.py"

MANIFEST = {
    "format": "qeapp",
    "format_version": 2,
    "abi_version": 6,
    "runtime": "native",
    "id": "org.novalinux.hello",
    "name": "Hello QEAF",
    "version": "1.0.0",
    "description": "Native QEAF v6 Material Design app on NovaLinux",
    "publisher": "NovaLinux",
    "author": "QEAF SDK",
    "entry": "native/arm64/app.qen",
    "icon": "assets/icon.rgba",
    "font": "google-sans-flex",
    "min_os": "0.2.0",
    "architecture": ["arm64"],
    "permissions": ["ui.display", "input.receive"],
    "dependencies": [],
    "signature": None,
}

CONTAINER = {
    "format": "vqea",
    "format_version": 1,
    "id": "org.novalinux.hello",
    "name": "Hello QEAF",
    "version": "1.0.0",
    "entry": "payload/hello.qeapp",
    "package": {"path": "payload/hello.qeapp"},
    "fonts": [],
    "advanced": {"features": []},
}


def write_json(path, data):
    path.write_text(json.dumps(data, indent=2, sort_keys=True) + "\n",
                    encoding="utf-8")


def load_vqea():
    """Load the SDK's .vqea writer so this script signs like the product does."""
    if not VQEA_CLI.is_file():
        raise SystemExit("VQEAF SDK not found at %s (set VQEAFENGINE)" % VQEA_CLI)
    spec = importlib.util.spec_from_file_location("qeaf_vqea", VQEA_CLI)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def build_vqea(package, output):
    """Wrap `package` in a .vqea with the SDK's real HMAC, then validate it.

    The manifest carries the payload size and SHA-256, and SIGNATURE is
    `vqea.sign_entries` over the same entry bytes that are written -- exactly what
    `vqea.py validate` checks.
    """
    vqea = load_vqea()
    payload_name = "payload/" + package.name
    payload = package.read_bytes()
    manifest = dict(CONTAINER)
    manifest.update({
        "entry": payload_name,
        "package": {
            "path": payload_name,
            "size": len(payload),
            "sha256": hashlib.sha256(payload).hexdigest(),
        },
    })
    entries = {
        "manifest.vqea.json": (json.dumps(manifest, indent=2, sort_keys=True)
                               + chr(10)).encode("utf-8"),
        payload_name: payload,
    }
    entries["SIGNATURE"] = vqea.sign_entries(entries).encode("ascii")
    vqea.write_bundle(entries, Path(output))
    vqea.validate_bundle(Path(output))
    return Path(output)


def build_vqea_decorated(package, output):
    """Build the same payload with font and asset metadata before `package`.

    `json.dumps(sort_keys=True)` puts `asset_library.size` and `fonts[].size`
    ahead of `package.size`; this is the fixture that used to make
    `qeaf-run` reject a valid bundle with "payload size does not match
    manifest". Keep it in the host test so the scoped parser cannot regress.
    """
    vqea = load_vqea()
    payload_name = "payload/" + package.name
    payload = package.read_bytes()
    font = b"PROBE-FONT"
    asset = b"PROBE-ASSET"
    font_name = "fonts/Probe.ttf"
    font_license = "fonts/licenses/OFL.txt"
    asset_name = "assets/probe/logo.bin"
    manifest = dict(CONTAINER)
    manifest.update({
        "entry": payload_name,
        "package": {
            "path": payload_name,
            "size": len(payload),
            "sha256": hashlib.sha256(payload).hexdigest(),
        },
        "fonts": [{
            "name": "Probe",
            "path": font_name,
            "size": len(font),
            "sha256": hashlib.sha256(font).hexdigest(),
            "license": font_license,
        }],
        "advanced": {
            "features": ["embedded-fonts", "advanced-assets", "asset-library"],
            "asset_count": 1,
            "asset_bytes": len(asset),
            "source_manifest": "manifest.json",
            "config": "release",
        },
        "asset_library": {
            "path": "assets",
            "file_count": 1,
            "size": len(asset),
            "roots": ["probe"],
            "skipped": [],
        },
    })
    entries = {
        "manifest.vqea.json": (json.dumps(manifest, indent=2, sort_keys=True)
                               + chr(10)).encode("utf-8"),
        payload_name: payload,
        font_name: font,
        font_license: b"OFL probe",
        asset_name: asset,
    }
    # This fixture is only useful if sorted JSON puts asset_library before
    # package; fail loudly if that ordering ever changes.
    manifest_bytes = entries["manifest.vqea.json"]
    if manifest_bytes.find(b'"asset_library"') >= manifest_bytes.find(b'"package"'):
        raise SystemExit("decorated fixture no longer reproduces the ordering bug")
    entries["SIGNATURE"] = vqea.sign_entries(entries).encode("ascii")
    vqea.write_bundle(entries, Path(output))
    vqea.validate_bundle(Path(output))
    return Path(output)


def zip_tree(root, output, stored=()):
    with zipfile.ZipFile(output, "w", zipfile.ZIP_STORED) as zf:
        for path in sorted(Path(root).rglob("*")):
            if not path.is_file():
                continue
            rel = path.relative_to(root).as_posix()
            info = zipfile.ZipInfo(rel, (1980, 1, 1, 0, 0, 0))
            info.compress_type = (zipfile.ZIP_STORED if rel in stored
                                  else zipfile.ZIP_DEFLATED)
            zf.writestr(info, path.read_bytes())


def main():
    subprocess.run([sys.executable, str(HERE / "make-qen.py"),
                    str(TEMPLATE / "src"), str(TEST / "app.qen")], check=True)

    if APP.exists():
        shutil.rmtree(APP)
    (APP / "native" / "arm64").mkdir(parents=True)
    (APP / "assets").mkdir(parents=True)
    write_json(APP / "manifest.json", MANIFEST)
    shutil.copy2(TEST / "app.qen", APP / "native" / "arm64" / "app.qen")
    shutil.copy2(TEMPLATE / "assets" / "icon.rgba", APP / "assets" / "icon.rgba")

    zip_tree(APP, TEST / "hello.qeapp")

    build_vqea(TEST / "hello.qeapp", TEST / "hello.vqea")

    runtime = HERE / "qeaf-run"
    if not runtime.is_file():
        raise SystemExit("build qeaf-run first (bash build.sh)")
    subprocess.run([sys.executable, str(HERE / "qeaf-bundle.py"),
                    "--runtime", str(runtime), "--app", str(APP),
                    "-o", str(TEST / "hello.vqea-run")], check=True)
    for name in ("hello.qeapp", "hello.vqea", "hello.vqea-run"):
        p = TEST / name
        print("%-18s %7d bytes" % (name, p.stat().st_size))


if __name__ == "__main__":
    main()
