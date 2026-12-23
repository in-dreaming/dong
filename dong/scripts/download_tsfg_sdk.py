#!/usr/bin/env python3
"""
tsfg Binary SDK Download & Verification Script

Downloads the official pre-compiled tsfg Binary SDK from GitHub Releases,
verifies archive SHA-256 and sdk-manifest.json integrity, normalizes the
unpacked directory layout, and writes an idempotent .installed.stamp file.

Uses Python 3 standard library only (zero third-party dependencies).

Usage:
    python scripts/download_tsfg_sdk.py [options]

Options:
    --version VERSION          Release tag (default: v1.0.0-rc.8)
    --platform PLATFORM        Target platform: windows-x64 | linux-x64 | linux-arm64 | macos-arm64
    --output DIR               Install directory (default: third_party/tsfg_sdk)
    --sha256 HEX               Override expected archive SHA-256 hex digest
    --sha256sums PATH          Optional local SHA256SUMS.txt for SDK, AOT, & runtime-targets archives
    --local-zip PATH           Use a local SDK archive instead of downloading
    --from-dir DIR             Offline cache/mirror directory to search for SDK, AOT, & runtime-targets archives
    --with-aot-toolchain       Also install companion tsfg-aot-toolchain-<platform>
    --local-aot-toolchain PATH Use a local AOT toolchain archive (alias: --local-aot-zip)
    --with-runtime-targets     Also install tsfg-runtime-targets-1.0.0.tar.gz into <output>/runtime-targets/
    --runtime-targets-only     Install or verify runtime-targets only (skip host base SDK)
    --local-runtime-targets P  Use a local tsfg-runtime-targets archive (.tar.gz)
    --verify-only              Verify an existing SDK installation without downloading
    --force                    Re-download and reinstall even if .installed.stamp matches

Environment variables:
    TSFG_SDK_MIRROR_BASE            Optional mirror base URL (replaces GitHub releases base)
    TSFG_SDK_CACHE_DIR              Optional local directory to resolve archives offline before downloading
    TSFG_SDK_LOCAL_ZIP              Optional local SDK archive path
    TSFG_SDK_LOCAL_AOT_ZIP          Optional local AOT toolchain archive path
    TSFG_SDK_LOCAL_RUNTIME_TARGETS  Optional local runtime-targets archive path
    GITHUB_TOKEN                    Optional GitHub bearer token for authenticated downloads
"""

import argparse
import hashlib
import json
import os
import platform as py_platform
import shutil
import stat
import sys
import tarfile
import tempfile
import urllib.error
import urllib.parse
import urllib.request
import zipfile
from pathlib import Path
from typing import Any, Dict, List, Optional, Tuple

TSFG_REPO = "xuelongling/tsfg"
DEFAULT_VERSION = "v1.0.0-rc.8"
DEFAULT_OUTPUT = "third_party/tsfg_sdk"
DEFAULT_RUNTIME_TARGETS_ASSET = "tsfg-runtime-targets-1.0.0.tar.gz"
GITHUB_RELEASE_BASE = "https://github.com"
STAMP_FILENAME = ".installed.stamp"
MANIFEST_FILENAME = "sdk-manifest.json"
MATRIX_MANIFEST_FILENAME = "matrix-manifest.json"
CHUNK_SIZE = 1024 * 1024  # 1 MiB

# Locked release checksums & asset names per (version, platform).
KNOWN_RELEASES: Dict[Tuple[str, str], Dict[str, Any]] = {
    ("v1.0.0-rc.8", "linux-x64"): {
        "asset": "tsfg-sdk-linux-x64.tar.gz",
        "aot_asset": "tsfg-aot-toolchain-linux-x64.tar.gz",
        "runtime_targets_asset": DEFAULT_RUNTIME_TARGETS_ASSET,
        "archive_ext": ".tar.gz",
        "archive_sha256": "5c700524a5ce9131f4e1a35c0c40ffa9312743e95317454e1e012219db21b2a2",
        "manifest_sha256": "6497e95958926e49fbc8560415bd2be35f613ff2ef6d77ca61b931eb5e3c365c",
        "aot_sha256": "fc8ebca96cddb15e03d02624076b38e6383d3f350666a253d59b90cb3a5d20f2",
        "aot_manifest_sha256": "7b35e5a2b7c501f6465885ea63794211bad2d079f5becaff0c04d549e99cd032",
        "runtime_targets_sha256": "10d8c6b613b99d97a826d025734396e6bc90e3022d4db1f43e3afbf50a335ebb",
        "runtime_targets_manifest_sha256": "3ad18d95cdb73f6a8cbe694b3d39495058408939288ffe77c0c777711fed3505",
        "published": True,
    },
    ("v1.0.0-rc.8", "linux-arm64"): {
        "asset": "tsfg-sdk-linux-arm64.tar.gz",
        "aot_asset": "tsfg-aot-toolchain-linux-arm64.tar.gz",
        "runtime_targets_asset": DEFAULT_RUNTIME_TARGETS_ASSET,
        "archive_ext": ".tar.gz",
        "archive_sha256": "11d23057e554ec623de681d38f4418b375e2aa8e4ed7effc56f12c1761c7e154",
        "manifest_sha256": "70e8ad9f9ce5d490a7aaeb9efeb2a18ec4070f47314ffafb64c064bdc8cf6446",
        "aot_sha256": "6a803a6c76c55242637aa9372aeb0791774b84771ab0fc2f7b5e60074e908f13",
        "aot_manifest_sha256": "791ebdf9f5459964e985296c59efa11510954bbd3283665d0993d992164bc9ac",
        "runtime_targets_sha256": "10d8c6b613b99d97a826d025734396e6bc90e3022d4db1f43e3afbf50a335ebb",
        "runtime_targets_manifest_sha256": "3ad18d95cdb73f6a8cbe694b3d39495058408939288ffe77c0c777711fed3505",
        "published": True,
    },
    ("v1.0.0-rc.8", "windows-x64"): {
        "asset": "tsfg-sdk-windows-x64.zip",
        "aot_asset": "tsfg-aot-toolchain-windows-x64.zip",
        "runtime_targets_asset": DEFAULT_RUNTIME_TARGETS_ASSET,
        "archive_ext": ".zip",
        "archive_sha256": "853a0ad925199cedc31517e26035e69e427cdafd2f4db1687ea8ab4cd5781877",
        "manifest_sha256": "eca0bcc6a25c64230455c8e8e82fc33a90ddc53378a1b2bd865c01c35dcdd1e4",
        "aot_sha256": "04654fa9a6572dcc07c751e9f7c4f9a2d8fd61049bf657a3fcacc2fa54df76b7",
        "aot_manifest_sha256": "e0b0d0679b50237551a00e5104d54218cce74bfecf97d91f28596418a6e413c3",
        "runtime_targets_sha256": "10d8c6b613b99d97a826d025734396e6bc90e3022d4db1f43e3afbf50a335ebb",
        "runtime_targets_manifest_sha256": "3ad18d95cdb73f6a8cbe694b3d39495058408939288ffe77c0c777711fed3505",
        "published": True,
    },
    ("v1.0.0-rc.8", "macos-arm64"): {
        "asset": "tsfg-sdk-macos-arm64.tar.gz",
        "aot_asset": "tsfg-aot-toolchain-macos-arm64.tar.gz",
        "runtime_targets_asset": DEFAULT_RUNTIME_TARGETS_ASSET,
        "archive_ext": ".tar.gz",
        "archive_sha256": None,
        "manifest_sha256": None,
        "aot_sha256": None,
        "aot_manifest_sha256": None,
        "runtime_targets_sha256": "10d8c6b613b99d97a826d025734396e6bc90e3022d4db1f43e3afbf50a335ebb",
        "runtime_targets_manifest_sha256": "3ad18d95cdb73f6a8cbe694b3d39495058408939288ffe77c0c777711fed3505",
        "published": False,
    },
    ("v1.0.0-rc.7", "linux-x64"): {
        "asset": "tsfg-sdk-linux-x64.tar.gz",
        "aot_asset": "tsfg-aot-toolchain-linux-x64.tar.gz",
        "runtime_targets_asset": DEFAULT_RUNTIME_TARGETS_ASSET,
        "archive_ext": ".tar.gz",
        "archive_sha256": "e55cfb57f12062adfc5e4fb02cb69af93fe46baebdd71c4df56cb8dcd2566b32",
        "manifest_sha256": "936700eba186006860c239c6b97166fd13832880ab661bba8b34736dfc27a9ce",
        "aot_sha256": "85418abf47df69842fa87487f982c21cae9788b64d761683be0faeb24eecb44a",
        "aot_manifest_sha256": "d459112426a2b3310ed0a5ee8452f25b23f3cfba66f737624f675fcbfa4f6735",
        "runtime_targets_sha256": "caa2ab3cd20e16ee2f7989745d7a578b6662c73121c5d5bab384c77f46ce8d7a",
        "runtime_targets_manifest_sha256": "c5e403b51d94d26ebfed2bc18ceba75994e15c3dd305b1e56d233a8aa9dfe898",
        "published": True,
    },
    ("v1.0.0-rc.7", "linux-arm64"): {
        "asset": "tsfg-sdk-linux-arm64.tar.gz",
        "aot_asset": "tsfg-aot-toolchain-linux-arm64.tar.gz",
        "runtime_targets_asset": DEFAULT_RUNTIME_TARGETS_ASSET,
        "archive_ext": ".tar.gz",
        "archive_sha256": "427f2e5a66c6681c895310e34d8ee83780b35d8c257afa841523cb51feb4b89e",
        "manifest_sha256": "960736fb6b3fb1bba3bff10bad13938c27d512287070747705b629ba553472d1",
        "aot_sha256": "cefd5ac52661c328765ad975ee6d29712fc4ffbe36c36fb5cdd2cbc26490e555",
        "aot_manifest_sha256": "fa87bae1e143bfb4e2a2fe457e6364105fe273b74251b6aeab00c7c1dca00324",
        "runtime_targets_sha256": "caa2ab3cd20e16ee2f7989745d7a578b6662c73121c5d5bab384c77f46ce8d7a",
        "runtime_targets_manifest_sha256": "c5e403b51d94d26ebfed2bc18ceba75994e15c3dd305b1e56d233a8aa9dfe898",
        "published": True,
    },
    ("v1.0.0-rc.7", "windows-x64"): {
        "asset": "tsfg-sdk-windows-x64.zip",
        "aot_asset": "tsfg-aot-toolchain-windows-x64.zip",
        "runtime_targets_asset": DEFAULT_RUNTIME_TARGETS_ASSET,
        "archive_ext": ".zip",
        "archive_sha256": None,
        "manifest_sha256": None,
        "aot_sha256": None,
        "aot_manifest_sha256": None,
        "runtime_targets_sha256": "caa2ab3cd20e16ee2f7989745d7a578b6662c73121c5d5bab384c77f46ce8d7a",
        "runtime_targets_manifest_sha256": "c5e403b51d94d26ebfed2bc18ceba75994e15c3dd305b1e56d233a8aa9dfe898",
        "published": False,
    },
    ("v1.0.0-rc.7", "macos-arm64"): {
        "asset": "tsfg-sdk-macos-arm64.tar.gz",
        "aot_asset": "tsfg-aot-toolchain-macos-arm64.tar.gz",
        "runtime_targets_asset": DEFAULT_RUNTIME_TARGETS_ASSET,
        "archive_ext": ".tar.gz",
        "archive_sha256": None,
        "manifest_sha256": None,
        "aot_sha256": None,
        "aot_manifest_sha256": None,
        "runtime_targets_sha256": "caa2ab3cd20e16ee2f7989745d7a578b6662c73121c5d5bab384c77f46ce8d7a",
        "runtime_targets_manifest_sha256": "c5e403b51d94d26ebfed2bc18ceba75994e15c3dd305b1e56d233a8aa9dfe898",
        "published": False,
    },
    ("v1.0.0-rc.6", "linux-x64"): {
        "asset": "tsfg-sdk-linux-x64.tar.gz",
        "aot_asset": "tsfg-aot-toolchain-linux-x64.tar.gz",
        "runtime_targets_asset": DEFAULT_RUNTIME_TARGETS_ASSET,
        "archive_ext": ".tar.gz",
        "archive_sha256": "ad4d30510448b88f4cabf640c434d91c6b5855bb73239ac896558c97a4c1d22b",
        "manifest_sha256": "54cc1b70a641a36fa65ed14c9ca95d236e9379919d4e7d98a5c0d22bcf4dc151",
        "aot_sha256": "66c86adc4b0c4885dd351eefbdfabdecafcabb08bce92fd7b9f1e7191398feaf",
        "runtime_targets_sha256": "13aeb2c4e233cea3ce08481e575baab05620893fb45a6363a14e6e199e2d1d47",
        "published": True,
    },
    ("v1.0.0-rc.6", "windows-x64"): {
        "asset": "tsfg-sdk-windows-x64.zip",
        "aot_asset": "tsfg-aot-toolchain-windows-x64.zip",
        "runtime_targets_asset": DEFAULT_RUNTIME_TARGETS_ASSET,
        "archive_ext": ".zip",
        "archive_sha256": None,
        "manifest_sha256": None,
        "aot_sha256": None,
        "runtime_targets_sha256": "13aeb2c4e233cea3ce08481e575baab05620893fb45a6363a14e6e199e2d1d47",
        "published": False,
    },
    ("v1.0.0-rc.6", "linux-arm64"): {
        "asset": "tsfg-sdk-linux-arm64.tar.gz",
        "aot_asset": "tsfg-aot-toolchain-linux-arm64.tar.gz",
        "runtime_targets_asset": DEFAULT_RUNTIME_TARGETS_ASSET,
        "archive_ext": ".tar.gz",
        "archive_sha256": None,
        "manifest_sha256": None,
        "aot_sha256": None,
        "runtime_targets_sha256": "13aeb2c4e233cea3ce08481e575baab05620893fb45a6363a14e6e199e2d1d47",
        "published": False,
    },
    ("v1.0.0-rc.6", "macos-arm64"): {
        "asset": "tsfg-sdk-macos-arm64.tar.gz",
        "aot_asset": "tsfg-aot-toolchain-macos-arm64.tar.gz",
        "runtime_targets_asset": DEFAULT_RUNTIME_TARGETS_ASSET,
        "archive_ext": ".tar.gz",
        "archive_sha256": None,
        "manifest_sha256": None,
        "aot_sha256": None,
        "runtime_targets_sha256": "13aeb2c4e233cea3ce08481e575baab05620893fb45a6363a14e6e199e2d1d47",
        "published": False,
    },
    ("v1.0.0-rc.5", "linux-x64"): {
        "asset": "tsfg-sdk-linux-x64.tar.gz",
        "aot_asset": "tsfg-aot-toolchain-linux-x64.tar.gz",
        "runtime_targets_asset": DEFAULT_RUNTIME_TARGETS_ASSET,
        "archive_ext": ".tar.gz",
        "archive_sha256": "96582d61d2c87a6686efb966d59ab474560c8d997b7d61d6e173f0b55ea20e98",
        "manifest_sha256": "1083b4bbd6b6bf573db2e77514e3e1dfbe7fb7d92582835ee03e959ee5601e1c",
        "aot_sha256": "4257952cc0b52e4005ef24beb1782ce22805e81576d56eb70a9656b12fe7dffe",
        "runtime_targets_sha256": "3c3e0c7760c42af708c273f12bce5e0f7b6d3952eb571a9140258e5feb37a70a",
        "published": True,
    },
    ("v1.0.0-rc.5", "windows-x64"): {
        "asset": "tsfg-sdk-windows-x64.zip",
        "aot_asset": "tsfg-aot-toolchain-windows-x64.zip",
        "runtime_targets_asset": DEFAULT_RUNTIME_TARGETS_ASSET,
        "archive_ext": ".zip",
        "archive_sha256": None,
        "manifest_sha256": None,
        "aot_sha256": None,
        "runtime_targets_sha256": "3c3e0c7760c42af708c273f12bce5e0f7b6d3952eb571a9140258e5feb37a70a",
        "published": False,
    },
    ("v1.0.0-rc.5", "linux-arm64"): {
        "asset": "tsfg-sdk-linux-arm64.tar.gz",
        "aot_asset": "tsfg-aot-toolchain-linux-arm64.tar.gz",
        "runtime_targets_asset": DEFAULT_RUNTIME_TARGETS_ASSET,
        "archive_ext": ".tar.gz",
        "archive_sha256": None,
        "manifest_sha256": None,
        "aot_sha256": None,
        "runtime_targets_sha256": "3c3e0c7760c42af708c273f12bce5e0f7b6d3952eb571a9140258e5feb37a70a",
        "published": False,
    },
    ("v1.0.0-rc.5", "macos-arm64"): {
        "asset": "tsfg-sdk-macos-arm64.tar.gz",
        "aot_asset": "tsfg-aot-toolchain-macos-arm64.tar.gz",
        "runtime_targets_asset": DEFAULT_RUNTIME_TARGETS_ASSET,
        "archive_ext": ".tar.gz",
        "archive_sha256": None,
        "manifest_sha256": None,
        "aot_sha256": None,
        "runtime_targets_sha256": "3c3e0c7760c42af708c273f12bce5e0f7b6d3952eb571a9140258e5feb37a70a",
        "published": False,
    },
    ("v1.0.0-rc.3", "windows-x64"): {
        "asset": "tsfg-windows-x64-sdk.zip",
        "archive_ext": ".zip",
        "archive_sha256": "72eb9d1fb818dccf4004487e2fd16689b24252596b81520d813adc037de0b89c",
        "manifest_sha256": "ce7800d89ed63f6c0f88b5a3fb0e3eb4c447286ee30893797e88d754cf1429c1",
        "published": True,
    },
    ("v1.0.0-rc.3", "linux-x64"): {
        "asset": "tsfg-linux-x64-sdk.tar.gz",
        "archive_ext": ".tar.gz",
        "archive_sha256": None,
        "manifest_sha256": None,
        "published": True,
    },
    ("v1.0.0-rc.2", "windows-x64"): {
        "asset": "tsfg-windows-x64-sdk.zip",
        "archive_ext": ".zip",
        "archive_sha256": "72215c5d1205d5b7b3bc32423fea7cdadac7afdf5d886d0d3e06db520faaa4e9",
        "manifest_sha256": "d1fe36e5faa2b9b83676753a398b9063fca06dfcae762e67cfa1322d79f201da",
        "published": True,
    },
    ("v1.0.0-rc.2", "linux-x64"): {
        "asset": "tsfg-linux-x64-sdk.tar.gz",
        "archive_ext": ".tar.gz",
        "archive_sha256": None,
        "manifest_sha256": None,
        "published": True,
    },
    ("v1.0.0-rc.1", "windows-x64"): {
        "asset": "tsfg-windows-x64-sdk.zip",
        "archive_ext": ".zip",
        "archive_sha256": "ff8d9acad53e1ef5a09a4172134c156905fb626c1828d0794b36e4279e86cb1f",
        "manifest_sha256": "76b6c7040f7f0357899c775be740b78ade274641e244a552d7a73439af7150ea",
        "published": True,
    },
    ("v1.0.0-rc.1", "linux-x64"): {
        "asset": "tsfg-linux-x64-sdk.tar.gz",
        "archive_ext": ".tar.gz",
        "archive_sha256": None,
        "manifest_sha256": None,
        "published": True,
    },
}


SUPPORTED_PLATFORMS = ("windows-x64", "linux-x64", "linux-arm64", "macos-arm64")


def published_platforms_for_version(version: str) -> List[str]:
    """Return host platforms published on GitHub Releases for `version`."""
    return [
        p
        for p in SUPPORTED_PLATFORMS
        if (version, p) in KNOWN_RELEASES and KNOWN_RELEASES[(version, p)].get("published", True)
    ]


def format_unpublished_platform_error(version: str, plat: str, asset_kind: str) -> str:
    """Build an actionable fail-fast error message for unpublished release host platforms."""
    pub = published_platforms_for_version(version)
    pub_str = ", ".join(pub) if pub else "(none)"
    is_aot = "aot" in asset_kind.lower()
    local_opt = (
        "--local-aot-toolchain <path> (or TSFG_SDK_LOCAL_AOT_TOOLCHAIN=<path>)"
        if is_aot
        else "--local-zip <path> (or TSFG_SDK_LOCAL_ZIP=<path>)"
    )
    lines = [
        f"Prebuilt tsfg {asset_kind} for {version} is not published for host platform '{plat}'.",
        f"  Published host platforms for {version}: {pub_str}",
        "  Actionable options:",
        f"    1) Pass a locally built archive via {local_opt} or --from-dir <dir> (TSFG_SDK_CACHE_DIR)",
        "    2) Point dong/build.env TSFG_SDK_PATH=<unpacked-sdk-dir> to a locally built SDK",
    ]
    if plat == "windows-x64":
        lines.append(
            "    3) Pin TSFG_SDK_VERSION=v1.0.0-rc.3 in dong/build.env (VM + hot-dll; static AOT requires rc.6+)"
        )
    else:
        lines.append(
            "    3) Or pin TSFG_SDK_VERSION=v1.0.0-rc.3 (windows-x64) / use a Linux x64 or ARM64 host or mirror (TSFG_SDK_MIRROR_BASE)"
        )
    return "\n".join(lines)


def detect_platform() -> str:
    """Detect current host platform string (windows-x64 | linux-x64 | linux-arm64 | macos-arm64)."""
    system = py_platform.system().lower()
    machine = py_platform.machine().lower()

    arch_map = {
        "x86_64": "x64",
        "amd64": "x64",
        "aarch64": "arm64",
        "arm64": "arm64",
    }
    arch = arch_map.get(machine, machine)

    if system == "windows":
        os_name = "windows"
    elif system == "linux":
        os_name = "linux"
    elif system == "darwin":
        os_name = "macos"
    else:
        raise RuntimeError(f"Unsupported host OS: {system}")

    plat = f"{os_name}-{arch}"
    if plat not in SUPPORTED_PLATFORMS:
        raise RuntimeError(
            f"Unsupported host platform for prebuilt tsfg Binary SDK: {plat} "
            f"(supported: {', '.join(SUPPORTED_PLATFORMS)})"
        )
    return plat


def get_release_spec(version: str, plat: str, sha256_override: Optional[str]) -> Dict[str, Any]:
    """Resolve asset metadata and expected hashes for (version, platform)."""
    if plat not in SUPPORTED_PLATFORMS:
        raise RuntimeError(f"Unsupported platform: {plat}")
    ext = ".zip" if plat.startswith("windows") else ".tar.gz"
    known = KNOWN_RELEASES.get((version, plat))
    if known is not None:
        spec: Dict[str, Any] = dict(known)
        spec.setdefault("aot_asset", f"tsfg-aot-toolchain-{plat}{ext}")
        spec.setdefault("runtime_targets_asset", DEFAULT_RUNTIME_TARGETS_ASSET)
        spec.setdefault("aot_sha256", None)
        spec.setdefault("aot_manifest_sha256", None)
        spec.setdefault("runtime_targets_sha256", None)
        spec.setdefault("runtime_targets_manifest_sha256", None)
        spec.setdefault("published", True)
    else:
        spec = {
            "asset": f"tsfg-sdk-{plat}{ext}",
            "aot_asset": f"tsfg-aot-toolchain-{plat}{ext}",
            "runtime_targets_asset": DEFAULT_RUNTIME_TARGETS_ASSET,
            "archive_ext": ext,
            "archive_sha256": None,
            "manifest_sha256": None,
            "aot_sha256": None,
            "aot_manifest_sha256": None,
            "runtime_targets_sha256": None,
            "runtime_targets_manifest_sha256": None,
            "published": True,
        }

    if sha256_override:
        spec["archive_sha256"] = strip_sha256_prefix(sha256_override)
        # Explicit --sha256 overrides the pinned archive digest; clear any stale pinned
        # manifest_sha256 from KNOWN_RELEASES while keeping per-file manifest verification active.
        spec["manifest_sha256"] = None
    return spec


def parse_sha256sums_file(path: Path) -> Dict[str, str]:
    """Parse standard `<64-hex>  <filename>` SHA256SUMS.txt into {basename: sha256}."""
    sums: Dict[str, str] = {}
    for raw_line in path.read_text(encoding="utf-8").splitlines():
        line = raw_line.strip()
        if not line or line.startswith("#"):
            continue
        parts = line.split(None, 1)
        if len(parts) == 2 and len(parts[0]) == 64:
            fname = parts[1].strip().lstrip("*")
            sums[Path(fname).name] = parts[0].lower()
    return sums


def required_core_files(plat: str) -> List[str]:
    """Return relative paths that must exist in a valid unpacked SDK."""
    if plat.startswith("windows"):
        return [
            "bin/tsfgc.exe",
            "include/tsfg_runtime.h",
            "lib/tsfg_runtime.lib",
            "stdlib/tsfg-prelude.d.ts",
            MANIFEST_FILENAME,
        ]
    return [
        "bin/tsfgc",
        "include/tsfg_runtime.h",
        "lib/libtsfg_runtime.a",
        "stdlib/tsfg-prelude.d.ts",
        MANIFEST_FILENAME,
    ]


def sha256_file(path: Path) -> str:
    """Compute lowercase SHA-256 hex digest of a file."""
    h = hashlib.sha256()
    with open(path, "rb") as f:
        while True:
            chunk = f.read(CHUNK_SIZE)
            if not chunk:
                break
            h.update(chunk)
    return h.hexdigest().lower()


def canonical_json_sha256(data: object) -> str:
    """Compute SHA-256 of canonical compact sorted JSON (UTF-8, no trailing newline)."""
    encoded = json.dumps(data, sort_keys=True, separators=(",", ":"), ensure_ascii=False).encode("utf-8")
    return hashlib.sha256(encoded).hexdigest().lower()


def strip_sha256_prefix(digest: str) -> str:
    """Normalize 'sha256:<hex>' or '<hex>' to lowercase hex string."""
    s = digest.strip().lower()
    if s.startswith("sha256:"):
        return s[len("sha256:"):]
    return s


def build_download_url(version: str, asset_name: str) -> Tuple[str, bool]:
    """Return (download_url, is_github)."""
    mirror = os.environ.get("TSFG_SDK_MIRROR_BASE", "").strip()
    if mirror:
        return f"{mirror.rstrip('/')}/{version}/{asset_name}", False
    return f"{GITHUB_RELEASE_BASE}/{TSFG_REPO}/releases/download/{version}/{asset_name}", True


def _normalized_origin(url: str) -> Tuple[str, str, Optional[int]]:
    """Return canonical (scheme, host, port) tuple for redirect origin checks."""
    parsed = urllib.parse.urlparse(url)
    scheme = parsed.scheme.lower()
    host = (parsed.hostname or "").lower()
    port = parsed.port
    if port is None:
        if scheme == "https":
            port = 443
        elif scheme == "http":
            port = 80
    return (scheme, host, port)


class _AuthStrippingRedirectHandler(urllib.request.HTTPRedirectHandler):
    """Strip Authorization header when following cross-origin redirects (e.g. GitHub -> S3)."""

    def redirect_request(self, req, fp, code, msg, headers, newurl):
        new_req = super().redirect_request(req, fp, code, msg, headers, newurl)
        if new_req is None:
            return None
        if _normalized_origin(req.full_url) != _normalized_origin(new_req.full_url):
            for hdr_dict in (new_req.headers, new_req.unredirected_hdrs):
                for key in [k for k in hdr_dict if k.lower() == "authorization"]:
                    del hdr_dict[key]
        return new_req


def _build_url_opener() -> urllib.request.OpenerDirector:
    """Create a URL opener that strips Authorization headers across cross-host redirects."""
    return urllib.request.build_opener(_AuthStrippingRedirectHandler())


def _download_github_api_asset(version: str, asset_name: str, dest_path: Path, token: str) -> str:
    """Download a release asset via GitHub Releases API (supports private repos)."""
    api_url = f"https://api.github.com/repos/{TSFG_REPO}/releases/tags/{version}"
    req = urllib.request.Request(
        api_url,
        headers={
            "User-Agent": "dong-download-tsfg-sdk/1.0",
            "Accept": "application/vnd.github+json",
            "Authorization": f"Bearer {token}",
        },
    )
    opener = _build_url_opener()
    with opener.open(req, timeout=60) as resp:
        release = json.loads(resp.read().decode("utf-8"))

    asset_url = None
    for asset in release.get("assets", []):
        if asset.get("name") == asset_name:
            asset_url = asset.get("url")
            break
    if not asset_url:
        raise RuntimeError(f"Asset '{asset_name}' not found in release '{version}' via GitHub API")

    return _stream_download(
        asset_url,
        dest_path,
        {
            "User-Agent": "dong-download-tsfg-sdk/1.0",
            "Accept": "application/octet-stream",
            "Authorization": f"Bearer {token}",
        },
    )


def _stream_download(url: str, dest_path: Path, headers: Dict[str, str]) -> str:
    """Stream-download URL to dest_path and return computed SHA-256 hex digest."""
    print(f"[tsfg-sdk] Downloading: {url}")
    req = urllib.request.Request(url, headers=headers)
    h = hashlib.sha256()
    downloaded = 0
    last_reported_mb = -1

    opener = _build_url_opener()
    with opener.open(req, timeout=180) as resp:
        total_hdr = resp.headers.get("Content-Length")
        total_bytes = int(total_hdr) if total_hdr and total_hdr.isdigit() else 0

        with open(dest_path, "wb") as out:
            while True:
                chunk = resp.read(CHUNK_SIZE)
                if not chunk:
                    break
                out.write(chunk)
                h.update(chunk)
                downloaded += len(chunk)

                mb = downloaded // (20 * 1024 * 1024)
                if mb > last_reported_mb:
                    last_reported_mb = mb
                    if total_bytes > 0:
                        pct = (downloaded * 100.0) / total_bytes
                        print(
                            f"[tsfg-sdk]   {downloaded / (1024 * 1024):.1f} / "
                            f"{total_bytes / (1024 * 1024):.1f} MiB ({pct:.1f}%)",
                            flush=True,
                        )
                    else:
                        print(
                            f"[tsfg-sdk]   {downloaded / (1024 * 1024):.1f} MiB downloaded",
                            flush=True,
                        )

    print(f"[tsfg-sdk] Downloaded {downloaded:,} bytes.")
    return h.hexdigest().lower()


def download_and_hash(url: str, dest_path: Path, is_github: bool, version: str, asset_name: str) -> str:
    """Stream-download URL (with GitHub API fallback when GITHUB_TOKEN is set) and return SHA-256."""
    headers = {
        "User-Agent": "dong-download-tsfg-sdk/1.0",
        "Accept": "application/octet-stream",
    }
    token = os.environ.get("GITHUB_TOKEN", "").strip()
    if token and is_github:
        headers["Authorization"] = f"Bearer {token}"

    try:
        return _stream_download(url, dest_path, headers)
    except urllib.error.HTTPError as e:
        if dest_path.exists():
            dest_path.unlink(missing_ok=True)
        if e.code == 404 and is_github and token:
            print("[tsfg-sdk] Direct release URL returned 404; retrying via GitHub Releases API...")
            try:
                return _download_github_api_asset(version, asset_name, dest_path, token)
            except Exception as api_err:
                if dest_path.exists():
                    dest_path.unlink(missing_ok=True)
                raise RuntimeError(f"GitHub API download failed for {asset_name}: {api_err}") from api_err
        raise RuntimeError(f"HTTP {e.code} while downloading {url}: {e.reason}") from e
    except Exception as e:
        if dest_path.exists():
            dest_path.unlink(missing_ok=True)
        raise RuntimeError(f"Failed to download {url}: {e}") from e


def _is_within_dir(base: Path, target: Path) -> bool:
    base_resolved = base.resolve()
    target_resolved = target.resolve()
    try:
        target_resolved.relative_to(base_resolved)
        return True
    except ValueError:
        return False


def _has_unsafe_path_syntax(member_name: str) -> bool:
    """Return True if an archive or manifest path is absolute or contains '..' segments."""
    norm = member_name.replace("\\", "/")
    if norm.startswith("/") or (len(norm) >= 2 and norm[1] == ":"):
        return True
    if ".." in norm.split("/"):
        return True
    return False


def _validate_tar_member(member: tarfile.TarInfo, dest_dir: Path) -> None:
    """Reject symlinks, hardlinks, device/FIFO nodes, and path traversal in tar archives."""
    if member.issym() or member.islnk():
        raise RuntimeError(f"Unsafe tar link member rejected: {member.name}")
    if member.ischr() or member.isblk() or member.isfifo() or member.isdev():
        raise RuntimeError(f"Unsafe tar special/device member rejected: {member.name}")
    if not (member.isreg() or member.isdir()):
        raise RuntimeError(f"Unsupported tar member type rejected: {member.name}")
    if _has_unsafe_path_syntax(member.name):
        raise RuntimeError(f"Unsafe tar member path: {member.name}")
    target = dest_dir / member.name
    if not _is_within_dir(dest_dir, target):
        raise RuntimeError(f"Unsafe tar member path: {member.name}")


def _normalize_manifest_relpath(rel_path: str) -> str:
    """Strip only leading './' segments without mangling dotfiles."""
    norm = rel_path.replace("\\", "/")
    while norm.startswith("./"):
        norm = norm[2:]
    return norm


def extract_archive(archive_path: Path, dest_dir: Path) -> None:
    """Safely extract .zip or .tar.gz archive into dest_dir."""
    print(f"[tsfg-sdk] Extracting archive to staging dir: {dest_dir}")
    dest_dir.mkdir(parents=True, exist_ok=True)

    name_lower = archive_path.name.lower()
    if name_lower.endswith(".zip"):
        with zipfile.ZipFile(archive_path, "r") as zf:
            for member in zf.infolist():
                zip_mode = (member.external_attr >> 16) & 0o170000
                if zip_mode == stat.S_IFLNK:
                    raise RuntimeError(f"Unsafe zip symlink member rejected: {member.filename}")
                if _has_unsafe_path_syntax(member.filename):
                    raise RuntimeError(f"Unsafe zip member path: {member.filename}")
                target = dest_dir / member.filename
                if not _is_within_dir(dest_dir, target):
                    raise RuntimeError(f"Unsafe zip member path: {member.filename}")
            zf.extractall(dest_dir)
    elif name_lower.endswith((".tar.gz", ".tgz", ".tar")):
        mode = "r:gz" if name_lower.endswith((".tar.gz", ".tgz")) else "r:"
        with tarfile.open(archive_path, mode) as tf:
            for member in tf.getmembers():
                _validate_tar_member(member, dest_dir)
            if sys.version_info >= (3, 12):
                tf.extractall(dest_dir, filter="data")
            else:
                tf.extractall(dest_dir)
    else:
        raise RuntimeError(f"Unsupported archive format: {archive_path.name}")


def normalize_top_level(staging_dir: Path) -> None:
    """Flatten single top-level wrapper directory (e.g. tsfg-sdk-linux-x64/ or tsfg-runtime-targets-1.0.0/)."""
    for _ in range(3):
        if (
            (staging_dir / "include" / "tsfg_runtime.h").is_file()
            or (staging_dir / MANIFEST_FILENAME).is_file()
            or (staging_dir / MATRIX_MANIFEST_FILENAME).is_file()
        ):
            return

        entries = [p for p in staging_dir.iterdir() if p.name != "__MACOSX"]
        if len(entries) != 1 or not entries[0].is_dir():
            return

        inner = entries[0]
        print(f"[tsfg-sdk] Flattening top-level directory: {inner.name}/")
        for child in list(inner.iterdir()):
            target = staging_dir / child.name
            if target.exists():
                if target.is_dir():
                    shutil.rmtree(target)
                else:
                    target.unlink()
            shutil.move(str(child), str(target))
        inner.rmdir()


def restore_posix_permissions(sdk_dir: Path, plat: str) -> None:
    """Ensure bin/* and companion toolchain binaries are executable on Linux/POSIX."""
    if plat.startswith("windows") or os.name == "nt":
        return
    for rel_dir in ("bin", "toolchain/llvm/bin", "toolchain/zig"):
        d = sdk_dir / rel_dir
        if not d.is_dir():
            continue
        for item in d.iterdir():
            if item.is_file():
                mode = stat.S_IMODE(item.stat().st_mode)
                new_mode = mode | stat.S_IRUSR | stat.S_IXUSR
                if mode & stat.S_IRGRP:
                    new_mode |= stat.S_IXGRP
                if mode & stat.S_IROTH:
                    new_mode |= stat.S_IXOTH
                new_mode &= ~(stat.S_IWGRP | stat.S_IWOTH)
                if new_mode != mode:
                    item.chmod(new_mode)


def extract_manifest_entries(manifest_data: object) -> List[Tuple[str, str]]:
    """Extract (relative_path, expected_sha256) pairs from sdk-manifest.json."""
    entries: List[Tuple[str, str]] = []
    if not isinstance(manifest_data, dict):
        return entries

    # Support multiple common manifest schemas:
    # 1) {"files": [{"path": "...", "sha256": "..."}, ...]}
    # 2) {"files": {"rel/path": "hex" | {"sha256": "hex"}}}
    # 3) {"artifacts": [...]} or {"entries": [...]}
    for key in ("files", "artifacts", "entries"):
        container = manifest_data.get(key)
        if isinstance(container, list):
            for item in container:
                if isinstance(item, dict):
                    rel = item.get("path") or item.get("file") or item.get("relpath")
                    digest = item.get("sha256") or item.get("hash")
                    if isinstance(rel, str) and isinstance(digest, str) and digest:
                        entries.append((rel, strip_sha256_prefix(digest)))
            if entries:
                return entries
        elif isinstance(container, dict):
            for rel, val in container.items():
                if isinstance(val, str) and val:
                    entries.append((str(rel), strip_sha256_prefix(val)))
                elif isinstance(val, dict):
                    digest = val.get("sha256") or val.get("hash")
                    if isinstance(digest, str) and digest:
                        entries.append((str(rel), strip_sha256_prefix(digest)))
            if entries:
                return entries

    return entries


def verify_sdk_tree(
    sdk_dir: Path,
    plat: str,
    expected_manifest_sha256: Optional[str],
    verify_manifest_files: bool = True,
) -> Tuple[bool, str, Optional[str]]:
    """
    Verify core files, sdk-manifest.json digest, and manifest file hashes.
    Returns (ok, error_message, actual_manifest_sha256).
    """
    missing = [rel for rel in required_core_files(plat) if not (sdk_dir / rel).is_file()]
    if missing:
        return False, f"Missing required SDK files: {', '.join(missing)}", None

    manifest_path = sdk_dir / MANIFEST_FILENAME
    try:
        manifest_data = json.loads(manifest_path.read_text(encoding="utf-8"))
    except Exception as e:
        return False, f"Failed to parse {MANIFEST_FILENAME}: {e}", None

    raw_manifest_sha = sha256_file(manifest_path)
    canon_manifest_sha = canonical_json_sha256(manifest_data)
    actual_manifest_sha = canon_manifest_sha

    if expected_manifest_sha256:
        exp = strip_sha256_prefix(expected_manifest_sha256)
        if canon_manifest_sha == exp:
            actual_manifest_sha = canon_manifest_sha
        elif raw_manifest_sha == exp:
            actual_manifest_sha = raw_manifest_sha
        else:
            return (
                False,
                f"{MANIFEST_FILENAME} SHA-256 mismatch: expected {exp}, "
                f"got canonical={canon_manifest_sha} raw={raw_manifest_sha}",
                canon_manifest_sha,
            )

    if verify_manifest_files:
        manifest_entries = extract_manifest_entries(manifest_data)
        if not manifest_entries:
            return (
                False,
                f"{MANIFEST_FILENAME} contains no verifiable file entries",
                actual_manifest_sha,
            )
        verified_count = 0
        for rel_path, expected_hex in manifest_entries:
            norm_rel = _normalize_manifest_relpath(rel_path)
            if not norm_rel or _has_unsafe_path_syntax(norm_rel):
                return (
                    False,
                    f"Unsafe path in {MANIFEST_FILENAME}: {rel_path}",
                    actual_manifest_sha,
                )
            if norm_rel == MANIFEST_FILENAME:
                continue
            full = sdk_dir / norm_rel
            if not _is_within_dir(sdk_dir, full):
                return (
                    False,
                    f"Path escapes SDK directory in {MANIFEST_FILENAME}: {rel_path}",
                    actual_manifest_sha,
                )
            if not full.is_file():
                return (
                    False,
                    f"File listed in {MANIFEST_FILENAME} is missing: {norm_rel}",
                    actual_manifest_sha,
                )
            actual_hex = sha256_file(full)
            if actual_hex != expected_hex:
                return (
                    False,
                    f"SHA-256 mismatch for {norm_rel}: expected {expected_hex}, got {actual_hex}",
                    actual_manifest_sha,
                )
            verified_count += 1
        if verified_count == 0:
            return (
                False,
                f"{MANIFEST_FILENAME} verified 0 file entries",
                actual_manifest_sha,
            )
        print(
            f"[tsfg-sdk] Verified {MANIFEST_FILENAME} "
            f"(sha256={actual_manifest_sha[:12]}..., {verified_count} manifest entries)."
        )

    return True, "", actual_manifest_sha


def check_fast_stamp(
    output_dir: Path,
    version: str,
    plat: str,
    expected_archive_sha256: Optional[str],
    expected_manifest_sha256: Optional[str],
) -> bool:
    """Fast idempotent check (<10 ms) against .installed.stamp and required core files."""
    stamp_path = output_dir / STAMP_FILENAME
    if not stamp_path.is_file():
        return False

    try:
        stamp = json.loads(stamp_path.read_text(encoding="utf-8"))
    except Exception:
        return False

    if stamp.get("version") != version or stamp.get("platform") != plat:
        return False

    if expected_archive_sha256 and stamp.get("archive_sha256") != strip_sha256_prefix(expected_archive_sha256):
        return False

    if expected_manifest_sha256 and stamp.get("manifest_sha256") != strip_sha256_prefix(expected_manifest_sha256):
        return False

    for rel in required_core_files(plat):
        if not (output_dir / rel).is_file():
            return False

    return True


def write_stamp(
    output_dir: Path,
    version: str,
    plat: str,
    asset: str,
    archive_sha256: str,
    manifest_sha256: Optional[str],
) -> None:
    """Atomically write .installed.stamp into output_dir."""
    stamp_data = {
        "repo": TSFG_REPO,
        "version": version,
        "platform": plat,
        "asset": asset,
        "archive_sha256": archive_sha256,
        "manifest_sha256": manifest_sha256 or "",
    }
    stamp_path = output_dir / STAMP_FILENAME
    tmp_stamp = output_dir / f"{STAMP_FILENAME}.tmp.{os.getpid()}"
    tmp_stamp.write_text(json.dumps(stamp_data, indent=2) + "\n", encoding="utf-8")
    os.replace(tmp_stamp, stamp_path)


def atomic_activate(staging_dir: Path, output_dir: Path) -> None:
    """Replace output_dir with staging_dir cleanly with rollback on failure."""
    backup_dir: Optional[Path] = None
    if output_dir.exists():
        backup_dir = output_dir.parent / f"{output_dir.name}.old.{os.getpid()}"
        if backup_dir.exists():
            shutil.rmtree(backup_dir)
        os.replace(output_dir, backup_dir)

    try:
        os.replace(staging_dir, output_dir)
    except Exception:
        if backup_dir and backup_dir.exists() and not output_dir.exists():
            os.replace(backup_dir, output_dir)
        raise
    else:
        if backup_dir and backup_dir.exists():
            shutil.rmtree(backup_dir, ignore_errors=True)


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Download and verify prebuilt tsfg Binary SDK."
    )
    parser.add_argument(
        "--version",
        default=DEFAULT_VERSION,
        help=f"tsfg release tag (default: {DEFAULT_VERSION})",
    )
    parser.add_argument(
        "--platform",
        default=None,
        choices=list(SUPPORTED_PLATFORMS),
        help="Target SDK platform (default: auto-detect host)",
    )
    parser.add_argument(
        "--output",
        default=DEFAULT_OUTPUT,
        help=f"SDK installation directory (default: {DEFAULT_OUTPUT})",
    )
    parser.add_argument(
        "--sha256",
        default=None,
        help="Override expected archive SHA-256 hex digest",
    )
    parser.add_argument(
        "--sha256sums",
        default=None,
        help="Optional local SHA256SUMS.txt file for verifying SDK and AOT toolchain archives",
    )
    parser.add_argument(
        "--local-zip",
        default=None,
        help="Use a local SDK archive (.zip or .tar.gz) instead of downloading",
    )
    parser.add_argument(
        "--from-dir",
        default=None,
        help="Offline cache/mirror directory to search for SDK, AOT toolchain, and runtime-targets archives",
    )
    parser.add_argument(
        "--with-aot-toolchain",
        action="store_true",
        help="Also download/install the companion tsfg-aot-toolchain-<platform> sibling directory",
    )
    parser.add_argument(
        "--local-aot-toolchain",
        "--local-aot-zip",
        dest="local_aot_toolchain",
        default=None,
        help="Use a local tsfg-aot-toolchain archive (.zip or .tar.gz) alongside the SDK",
    )
    parser.add_argument(
        "--with-runtime-targets",
        action="store_true",
        help="Also download/install tsfg-runtime-targets-1.0.0.tar.gz into <output>/runtime-targets/",
    )
    parser.add_argument(
        "--runtime-targets-only",
        action="store_true",
        help="Only install or verify runtime-targets (skip host base SDK check/download; useful on unpublished hosts)",
    )
    parser.add_argument(
        "--local-runtime-targets",
        dest="local_runtime_targets",
        default=None,
        help="Use a local tsfg-runtime-targets archive (.tar.gz) instead of downloading",
    )
    parser.add_argument(
        "--runtime-targets-sha256",
        default=None,
        help="Override expected SHA-256 hex digest for the runtime-targets archive",
    )
    parser.add_argument(
        "--verify-only",
        action="store_true",
        help="Verify existing installation without downloading",
    )
    parser.add_argument(
        "--force",
        action="store_true",
        help="Force re-download and re-install even if stamp matches",
    )

    args = parser.parse_args()

    try:
        plat = args.platform or detect_platform()
        spec = get_release_spec(args.version, plat, args.sha256)
    except RuntimeError as e:
        print(f"[tsfg-sdk] ERROR: {e}", file=sys.stderr)
        return 1

    sums_map: Dict[str, str] = {}
    if args.sha256sums:
        sums_path = Path(args.sha256sums)
        if not sums_path.is_file():
            print(f"[tsfg-sdk] ERROR: SHA256SUMS file not found: {sums_path}", file=sys.stderr)
            return 1
        sums_map = parse_sha256sums_file(sums_path)

    output_dir = Path(args.output).resolve()
    expected_archive_sha = spec["archive_sha256"]
    expected_manifest_sha = spec["manifest_sha256"]
    asset_name = spec["asset"] or ""
    aot_asset_name = spec.get("aot_asset") or f"tsfg-aot-toolchain-{plat}{spec['archive_ext']}"
    rt_asset_name = spec.get("runtime_targets_asset") or DEFAULT_RUNTIME_TARGETS_ASSET
    cache_dir_raw = args.from_dir or os.environ.get("TSFG_SDK_CACHE_DIR", "").strip() or None
    cache_dir = Path(cache_dir_raw).resolve() if cache_dir_raw else None

    def find_cached_asset(name: str) -> Optional[str]:
        if cache_dir is None or not name:
            return None
        for candidate in (cache_dir / name, cache_dir / args.version / name):
            if candidate.is_file():
                return str(candidate)
        return None

    local_zip = (
        args.local_zip
        or os.environ.get("TSFG_SDK_LOCAL_ZIP", "").strip()
        or find_cached_asset(asset_name)
        or None
    )
    local_aot = (
        args.local_aot_toolchain
        or os.environ.get("TSFG_SDK_LOCAL_AOT_TOOLCHAIN", "").strip()
        or os.environ.get("TSFG_SDK_LOCAL_AOT_ZIP", "").strip()
        or find_cached_asset(aot_asset_name)
        or None
    )
    local_rt = (
        args.local_runtime_targets
        or os.environ.get("TSFG_SDK_LOCAL_RUNTIME_TARGETS", "").strip()
        or find_cached_asset(rt_asset_name)
        or None
    )
    has_mirror = bool(os.environ.get("TSFG_SDK_MIRROR_BASE", "").strip())

    # Populate expected checksums from SHA256SUMS.txt before Mode 1/2 checks.
    if not expected_archive_sha and sums_map:
        if local_zip and Path(local_zip).name in sums_map:
            expected_archive_sha = sums_map[Path(local_zip).name]
        elif asset_name in sums_map:
            expected_archive_sha = sums_map[asset_name]

    want_aot = bool(args.with_aot_toolchain or local_aot)
    aot_out_dir = output_dir.parent / f"tsfg-aot-toolchain-{plat}"
    expected_aot_sha: Optional[str] = spec.get("aot_sha256")
    expected_aot_manifest_sha: Optional[str] = spec.get("aot_manifest_sha256")
    if not expected_aot_sha and sums_map:
        if local_aot and Path(local_aot).name in sums_map:
            expected_aot_sha = sums_map[Path(local_aot).name]
        elif aot_asset_name in sums_map:
            expected_aot_sha = sums_map[aot_asset_name]

    rt_only = bool(args.runtime_targets_only)
    want_rt = bool(rt_only or args.with_runtime_targets or local_rt)
    rt_out_dir = output_dir / "runtime-targets"
    expected_rt_sha: Optional[str] = (
        strip_sha256_prefix(args.runtime_targets_sha256)
        if args.runtime_targets_sha256
        else spec.get("runtime_targets_sha256")
    )
    expected_rt_manifest_sha: Optional[str] = (
        None if args.runtime_targets_sha256 else spec.get("runtime_targets_manifest_sha256")
    )
    if not expected_rt_sha and sums_map:
        if local_rt and Path(local_rt).name in sums_map:
            expected_rt_sha = sums_map[Path(local_rt).name]
        elif rt_asset_name in sums_map:
            expected_rt_sha = sums_map[rt_asset_name]

    # Pre-hash explicit --local-* files so Mode 2 compares their actual SHA-256 against
    # `.installed.stamp` instead of skipping when pinned hashes are None.
    local_zip_sha: Optional[str] = None
    if local_zip:
        local_zip_path = Path(local_zip)
        if not local_zip_path.is_file():
            print(f"[tsfg-sdk] ERROR: Local archive not found: {local_zip_path}", file=sys.stderr)
            return 1
        local_zip_sha = sha256_file(local_zip_path)

    local_aot_sha: Optional[str] = None
    if local_aot:
        local_aot_path = Path(local_aot)
        if not local_aot_path.is_file():
            print(f"[tsfg-sdk] ERROR: Local AOT toolchain archive not found: {local_aot_path}", file=sys.stderr)
            return 1
        local_aot_sha = sha256_file(local_aot_path)
        if expected_aot_sha and local_aot_sha != strip_sha256_prefix(expected_aot_sha):
            expected_aot_manifest_sha = None

    local_rt_sha: Optional[str] = None
    if local_rt:
        local_rt_path = Path(local_rt)
        if not local_rt_path.is_file():
            print(f"[tsfg-sdk] ERROR: Local runtime-targets archive not found: {local_rt_path}", file=sys.stderr)
            return 1
        local_rt_sha = sha256_file(local_rt_path)
        if expected_rt_sha and local_rt_sha != strip_sha256_prefix(expected_rt_sha):
            expected_rt_manifest_sha = None

    def read_stamp_manifest_sha(target_dir: Path) -> Optional[str]:
        stamp_path = target_dir / STAMP_FILENAME
        if not stamp_path.is_file():
            return None
        try:
            st = json.loads(stamp_path.read_text(encoding="utf-8"))
        except Exception:
            return None
        val = st.get("manifest_sha256")
        if isinstance(val, str) and val.strip():
            return strip_sha256_prefix(val)
        return None

    def required_runtime_target_files() -> Tuple[str, ...]:
        base = (
            "lib/wasm32-web-single/libtsfg_runtime.a",
            "lib/wasm32-web-shared/libtsfg_runtime.a",
        )
        if args.version in ("v1.0.0-rc.5", "v1.0.0-rc.6"):
            return base
        return base + (
            "lib/linux-arm64/libtsfg_runtime.a",
            "lib/macos-arm64/libtsfg_runtime.a",
            "lib/android-arm64/libtsfg_runtime.a",
            "lib/ios-arm64/libtsfg_runtime.a",
            "lib/ios-arm64-sim/libtsfg_runtime.a",
        )

    def check_aot_stamp(aot_dir: Path, required_sha: Optional[str] = None) -> bool:
        stamp_path = aot_dir / STAMP_FILENAME
        if not stamp_path.is_file() or not (aot_dir / MANIFEST_FILENAME).is_file():
            return False
        try:
            st = json.loads(stamp_path.read_text(encoding="utf-8"))
        except Exception:
            return False
        if st.get("version") != args.version or st.get("platform") != plat:
            return False
        if expected_aot_sha and st.get("archive_sha256") != strip_sha256_prefix(expected_aot_sha):
            return False
        if expected_aot_manifest_sha and st.get("manifest_sha256") != strip_sha256_prefix(expected_aot_manifest_sha):
            return False
        if required_sha and st.get("archive_sha256") != strip_sha256_prefix(required_sha):
            return False
        return True

    def verify_aot_tree(
        aot_dir: Path,
        expected_manifest: Optional[str] = None,
        stamp_manifest: Optional[str] = None,
    ) -> Tuple[bool, str, Optional[str]]:
        manifest_path = aot_dir / MANIFEST_FILENAME
        if not manifest_path.is_file():
            return False, f"Missing {MANIFEST_FILENAME} in AOT toolchain", None
        try:
            manifest_data = json.loads(manifest_path.read_text(encoding="utf-8"))
        except Exception as e:
            return False, f"Failed to parse AOT {MANIFEST_FILENAME}: {e}", None
        raw_manifest_sha = sha256_file(manifest_path)
        canon_manifest_sha = canonical_json_sha256(manifest_data)
        actual_manifest_sha = canon_manifest_sha

        if expected_manifest:
            exp = strip_sha256_prefix(expected_manifest)
            if canon_manifest_sha == exp:
                actual_manifest_sha = canon_manifest_sha
            elif raw_manifest_sha == exp:
                actual_manifest_sha = raw_manifest_sha
            else:
                return (
                    False,
                    f"AOT {MANIFEST_FILENAME} SHA-256 mismatch: expected {exp}, "
                    f"got canonical={canon_manifest_sha} raw={raw_manifest_sha}",
                    canon_manifest_sha,
                )
        if stamp_manifest:
            st_exp = strip_sha256_prefix(stamp_manifest)
            if canon_manifest_sha != st_exp and raw_manifest_sha != st_exp:
                return (
                    False,
                    f"AOT {MANIFEST_FILENAME} SHA-256 mismatch against {STAMP_FILENAME}: "
                    f"stamp={st_exp}, got canonical={canon_manifest_sha} raw={raw_manifest_sha}",
                    canon_manifest_sha,
                )

        manifest_entries = extract_manifest_entries(manifest_data)
        if not manifest_entries:
            return False, f"AOT {MANIFEST_FILENAME} contains no verifiable file entries", actual_manifest_sha
        verified_count = 0
        for rel_path, expected_hex in manifest_entries:
            norm_rel = _normalize_manifest_relpath(rel_path)
            if not norm_rel or _has_unsafe_path_syntax(norm_rel):
                return False, f"Unsafe path in AOT {MANIFEST_FILENAME}: {rel_path}", actual_manifest_sha
            if norm_rel == MANIFEST_FILENAME:
                continue
            full = aot_dir / norm_rel
            if not _is_within_dir(aot_dir, full) or not full.is_file():
                return False, f"File listed in AOT {MANIFEST_FILENAME} is missing: {norm_rel}", actual_manifest_sha
            actual_hex = sha256_file(full)
            if actual_hex != expected_hex:
                return (
                    False,
                    f"AOT SHA-256 mismatch for {norm_rel}: expected {expected_hex}, got {actual_hex}",
                    actual_manifest_sha,
                )
            verified_count += 1
        if verified_count == 0:
            return False, f"AOT {MANIFEST_FILENAME} verified 0 file entries", actual_manifest_sha
        return True, "", actual_manifest_sha

    def check_rt_stamp(rt_dir: Path, required_sha: Optional[str] = None) -> bool:
        stamp_path = rt_dir / STAMP_FILENAME
        if not stamp_path.is_file() or not (rt_dir / MATRIX_MANIFEST_FILENAME).is_file():
            return False
        for req_rt in required_runtime_target_files():
            if not (rt_dir / req_rt).is_file():
                return False
        try:
            st = json.loads(stamp_path.read_text(encoding="utf-8"))
        except Exception:
            return False
        if st.get("version") != args.version:
            return False
        if expected_rt_sha and st.get("archive_sha256") != strip_sha256_prefix(expected_rt_sha):
            return False
        if expected_rt_manifest_sha and st.get("manifest_sha256") != strip_sha256_prefix(expected_rt_manifest_sha):
            return False
        if required_sha and st.get("archive_sha256") != strip_sha256_prefix(required_sha):
            return False
        return True

    def verify_rt_tree(
        rt_dir: Path,
        expected_manifest: Optional[str] = None,
        stamp_manifest: Optional[str] = None,
    ) -> Tuple[bool, str, Optional[str]]:
        manifest_path = rt_dir / MATRIX_MANIFEST_FILENAME
        if not manifest_path.is_file():
            return False, f"Missing {MATRIX_MANIFEST_FILENAME} in runtime-targets", None
        try:
            manifest_data = json.loads(manifest_path.read_text(encoding="utf-8"))
        except Exception as e:
            return False, f"Failed to parse {MATRIX_MANIFEST_FILENAME}: {e}", None
        raw_manifest_sha = sha256_file(manifest_path)
        canon_manifest_sha = canonical_json_sha256(manifest_data)
        actual_manifest_sha = canon_manifest_sha

        if expected_manifest:
            exp = strip_sha256_prefix(expected_manifest)
            if canon_manifest_sha == exp:
                actual_manifest_sha = canon_manifest_sha
            elif raw_manifest_sha == exp:
                actual_manifest_sha = raw_manifest_sha
            else:
                return (
                    False,
                    f"{MATRIX_MANIFEST_FILENAME} SHA-256 mismatch: expected {exp}, "
                    f"got canonical={canon_manifest_sha} raw={raw_manifest_sha}",
                    canon_manifest_sha,
                )
        if stamp_manifest:
            st_exp = strip_sha256_prefix(stamp_manifest)
            if canon_manifest_sha != st_exp and raw_manifest_sha != st_exp:
                return (
                    False,
                    f"{MATRIX_MANIFEST_FILENAME} SHA-256 mismatch against {STAMP_FILENAME}: "
                    f"stamp={st_exp}, got canonical={canon_manifest_sha} raw={raw_manifest_sha}",
                    canon_manifest_sha,
                )

        targets = manifest_data.get("targets") if isinstance(manifest_data, dict) else None
        if not isinstance(targets, list) or not targets:
            return False, f"{MATRIX_MANIFEST_FILENAME} has no targets list", actual_manifest_sha

        verified_targets = 0
        for item in targets:
            if not isinstance(item, dict):
                return False, f"Invalid non-object target entry in {MATRIX_MANIFEST_FILENAME}", actual_manifest_sha
            rel = item.get("path")
            digest = item.get("sha256")
            if not isinstance(rel, str) or not rel.strip():
                return False, f"Target entry missing path in {MATRIX_MANIFEST_FILENAME}", actual_manifest_sha
            norm_rel = _normalize_manifest_relpath(rel)
            if not norm_rel or _has_unsafe_path_syntax(norm_rel):
                return False, f"Unsafe path in {MATRIX_MANIFEST_FILENAME}: {rel}", actual_manifest_sha
            if not isinstance(digest, str) or not digest.strip():
                return (
                    False,
                    f"Missing sha256 digest in {MATRIX_MANIFEST_FILENAME} for target: {norm_rel}",
                    actual_manifest_sha,
                )
            full = rt_dir / norm_rel
            if not _is_within_dir(rt_dir, full) or not full.is_file():
                return (
                    False,
                    f"File listed in {MATRIX_MANIFEST_FILENAME} is missing: {norm_rel}",
                    actual_manifest_sha,
                )
            expected_hex = strip_sha256_prefix(digest)
            actual_hex = sha256_file(full)
            if actual_hex != expected_hex:
                return (
                    False,
                    f"runtime-targets SHA-256 mismatch for {norm_rel}: expected {expected_hex}, got {actual_hex}",
                    actual_manifest_sha,
                )
            verified_targets += 1

        if verified_targets == 0:
            return False, f"{MATRIX_MANIFEST_FILENAME} verified 0 runtime targets", actual_manifest_sha

        for req_rt in required_runtime_target_files():
            if not (rt_dir / req_rt).is_file():
                return (
                    False,
                    f"Missing required runtime target: {req_rt}",
                    actual_manifest_sha,
                )

        print(
            f"[tsfg-sdk] Verified {MATRIX_MANIFEST_FILENAME} "
            f"(sha256={actual_manifest_sha[:12]}..., {verified_targets} runtime targets)."
        )
        return True, "", actual_manifest_sha

    # Mode 1: --verify-only performs full tree + manifest + stamp integrity check.
    if args.verify_only:
        if not output_dir.is_dir():
            print(f"[tsfg-sdk] ERROR: SDK directory not found: {output_dir}", file=sys.stderr)
            return 1
        if not rt_only:
            if not check_fast_stamp(
                output_dir, args.version, plat, expected_archive_sha, expected_manifest_sha
            ) or (
                local_zip_sha is not None
                and not check_fast_stamp(output_dir, args.version, plat, local_zip_sha, None)
            ):
                print(
                    f"[tsfg-sdk] ERROR: {output_dir / STAMP_FILENAME} missing or mismatched "
                    f"for {args.version} ({plat})",
                    file=sys.stderr,
                )
                return 1
            sdk_manifest_check = expected_manifest_sha or read_stamp_manifest_sha(output_dir)
            ok, err, _ = verify_sdk_tree(
                output_dir, plat, sdk_manifest_check, verify_manifest_files=True
            )
            if not ok:
                print(f"[tsfg-sdk] ERROR: {err}", file=sys.stderr)
                return 1
        if want_aot and not rt_only:
            if not aot_out_dir.is_dir() or not check_aot_stamp(aot_out_dir, local_aot_sha):
                print(
                    f"[tsfg-sdk] ERROR: AOT toolchain stamp missing or mismatched at {aot_out_dir}",
                    file=sys.stderr,
                )
                return 1
            aot_stamp_manifest = read_stamp_manifest_sha(aot_out_dir)
            if not expected_aot_manifest_sha and not aot_stamp_manifest:
                print(
                    f"[tsfg-sdk] ERROR: AOT toolchain {STAMP_FILENAME} missing manifest_sha256 at {aot_out_dir}",
                    file=sys.stderr,
                )
                return 1
            aot_ok, aot_err, _ = verify_aot_tree(
                aot_out_dir,
                expected_manifest=expected_aot_manifest_sha,
                stamp_manifest=aot_stamp_manifest,
            )
            if not aot_ok:
                print(f"[tsfg-sdk] ERROR: {aot_err}", file=sys.stderr)
                return 1
        if want_rt:
            if not rt_out_dir.is_dir() or not check_rt_stamp(rt_out_dir, local_rt_sha):
                print(
                    f"[tsfg-sdk] ERROR: runtime-targets stamp missing or mismatched at {rt_out_dir}",
                    file=sys.stderr,
                )
                return 1
            rt_stamp_manifest = read_stamp_manifest_sha(rt_out_dir)
            if not expected_rt_manifest_sha and not rt_stamp_manifest:
                print(
                    f"[tsfg-sdk] ERROR: runtime-targets {STAMP_FILENAME} missing manifest_sha256 at {rt_out_dir}",
                    file=sys.stderr,
                )
                return 1
            rt_ok, rt_err, _ = verify_rt_tree(
                rt_out_dir,
                expected_manifest=expected_rt_manifest_sha,
                stamp_manifest=rt_stamp_manifest,
            )
            if not rt_ok:
                print(f"[tsfg-sdk] ERROR: {rt_err}", file=sys.stderr)
                return 1
        if rt_only:
            print(f"[tsfg-sdk] OK: verified runtime-targets ({args.version}) at {rt_out_dir}")
        else:
            print(f"[tsfg-sdk] OK: verified {args.version} ({plat}) at {output_dir}")
        return 0

    sdk_up_to_date = rt_only or (
        not args.force
        and check_fast_stamp(output_dir, args.version, plat, expected_archive_sha, expected_manifest_sha)
        and (
            local_zip_sha is None
            or check_fast_stamp(output_dir, args.version, plat, local_zip_sha, None)
        )
    )
    aot_up_to_date = rt_only or (not want_aot) or (not args.force and check_aot_stamp(aot_out_dir, local_aot_sha))
    rt_up_to_date = (not want_rt) or (sdk_up_to_date and not args.force and check_rt_stamp(rt_out_dir, local_rt_sha))

    # Mode 2: Fast idempotent check (<10 ms) unless --force.
    if sdk_up_to_date and aot_up_to_date and rt_up_to_date:
        print(f"[tsfg-sdk] Up to date: {args.version} ({plat}) at {output_dir}")
        return 0

    # Fail fast for unpublished host platforms before hitting GitHub Releases (404 / unpinned None).
    if not sdk_up_to_date and not local_zip and not has_mirror and not spec.get("published", True):
        print(
            f"[tsfg-sdk] ERROR: {format_unpublished_platform_error(args.version, plat, 'Binary SDK')}",
            file=sys.stderr,
        )
        return 1
    if want_aot and not aot_up_to_date and not local_aot and not has_mirror and not spec.get("published", True):
        print(
            f"[tsfg-sdk] ERROR: {format_unpublished_platform_error(args.version, plat, 'AOT toolchain')}",
            file=sys.stderr,
        )
        return 1

    # Mode 3: Acquire archive (local fallback or streaming download) and verify SHA-256.
    output_dir.parent.mkdir(parents=True, exist_ok=True)
    staging_dir = output_dir.parent / f"{output_dir.name}.tmp.{os.getpid()}"
    if staging_dir.exists():
        shutil.rmtree(staging_dir)

    tmp_download_dir: Optional[str] = None
    try:
        if not sdk_up_to_date:
            if local_zip:
                archive_path = Path(local_zip)
                print(f"[tsfg-sdk] Using local archive: {archive_path}")
                actual_archive_sha = local_zip_sha or sha256_file(archive_path)
            else:
                tmp_download_dir = tempfile.mkdtemp(prefix="tsfg_sdk_dl_")
                archive_path = Path(tmp_download_dir) / asset_name
                url, is_github = build_download_url(args.version, asset_name)
                actual_archive_sha = download_and_hash(
                    url, archive_path, is_github, args.version, asset_name
                )

            if expected_archive_sha:
                exp_archive_sha = strip_sha256_prefix(expected_archive_sha)
                if actual_archive_sha != exp_archive_sha:
                    if tmp_download_dir and archive_path.exists():
                        archive_path.unlink(missing_ok=True)
                    print(
                        f"[tsfg-sdk] ERROR: Archive SHA-256 mismatch!\n"
                        f"  expected: {exp_archive_sha}\n"
                        f"  actual:   {actual_archive_sha}",
                        file=sys.stderr,
                    )
                    return 1
                print(f"[tsfg-sdk] Archive SHA-256 verified: {actual_archive_sha}")
            else:
                print(f"[tsfg-sdk] Archive SHA-256 computed (unpinned): {actual_archive_sha}")

            # Extract into same-volume staging directory and normalize top-level layout.
            extract_archive(archive_path, staging_dir)
            normalize_top_level(staging_dir)
            restore_posix_permissions(staging_dir, plat)

            # Verify manifest + unpacked binaries before atomic activation.
            ok, err, actual_manifest_sha = verify_sdk_tree(
                staging_dir, plat, expected_manifest_sha, verify_manifest_files=True
            )
            if not ok:
                print(f"[tsfg-sdk] ERROR: Unpacked SDK verification failed: {err}", file=sys.stderr)
                return 1

            # Atomically activate output_dir and write .installed.stamp last.
            atomic_activate(staging_dir, output_dir)
            write_stamp(
                output_dir=output_dir,
                version=args.version,
                plat=plat,
                asset=asset_name,
                archive_sha256=actual_archive_sha,
                manifest_sha256=actual_manifest_sha,
            )
            print(f"[tsfg-sdk] Installed {args.version} ({plat}) to {output_dir}")
        else:
            if rt_only:
                output_dir.mkdir(parents=True, exist_ok=True)
                print(f"[tsfg-sdk] --runtime-targets-only: installing runtime-targets into {rt_out_dir}...")
            else:
                print(f"[tsfg-sdk] Base SDK up to date at {output_dir}; installing companion packages...")

        # Optional companion AOT toolchain (`tsfg-aot-toolchain-<platform>`, auto-discovered by `tsfgc`).
        if want_aot and not aot_up_to_date:
            aot_staging = output_dir.parent / f"tsfg-aot-toolchain-{plat}.tmp.{os.getpid()}"
            if aot_staging.exists():
                shutil.rmtree(aot_staging)
            try:
                if local_aot:
                    aot_archive = Path(local_aot)
                    print(f"[tsfg-sdk] Using local AOT toolchain archive: {aot_archive}")
                    actual_aot_sha = local_aot_sha or sha256_file(aot_archive)
                else:
                    if not tmp_download_dir:
                        tmp_download_dir = tempfile.mkdtemp(prefix="tsfg_sdk_dl_")
                    aot_archive = Path(tmp_download_dir) / aot_asset_name
                    aot_url, aot_is_gh = build_download_url(args.version, aot_asset_name)
                    actual_aot_sha = download_and_hash(
                        aot_url, aot_archive, aot_is_gh, args.version, aot_asset_name
                    )

                if expected_aot_sha:
                    exp_aot_norm = strip_sha256_prefix(expected_aot_sha)
                    if actual_aot_sha != exp_aot_norm:
                        print(
                            f"[tsfg-sdk] ERROR: AOT toolchain SHA-256 mismatch!\n"
                            f"  expected: {exp_aot_norm}\n"
                            f"  actual:   {actual_aot_sha}",
                            file=sys.stderr,
                        )
                        return 1
                    print(f"[tsfg-sdk] AOT toolchain SHA-256 verified: {actual_aot_sha}")
                else:
                    print(f"[tsfg-sdk] AOT toolchain SHA-256 computed (unpinned): {actual_aot_sha}")

                extract_archive(aot_archive, aot_staging)
                normalize_top_level(aot_staging)
                restore_posix_permissions(aot_staging, plat)
                aot_ok, aot_err, actual_aot_manifest_sha = verify_aot_tree(
                    aot_staging, expected_manifest=expected_aot_manifest_sha
                )
                if not aot_ok:
                    print(f"[tsfg-sdk] ERROR: Unpacked AOT toolchain verification failed: {aot_err}", file=sys.stderr)
                    return 1
                atomic_activate(aot_staging, aot_out_dir)
                write_stamp(
                    output_dir=aot_out_dir,
                    version=args.version,
                    plat=plat,
                    asset=aot_asset_name,
                    archive_sha256=actual_aot_sha,
                    manifest_sha256=actual_aot_manifest_sha,
                )
                print(f"[tsfg-sdk] Installed companion AOT toolchain ({plat}) to {aot_out_dir}")
            finally:
                if aot_staging.exists():
                    shutil.rmtree(aot_staging, ignore_errors=True)

        # Optional cross-platform runtime targets matrix (`<output>/runtime-targets/`, including
        # `lib/wasm32-web-single/libtsfg_runtime.a` and `lib/wasm32-web-shared/libtsfg_runtime.a`).
        if want_rt and not rt_up_to_date:
            rt_staging = output_dir / f"runtime-targets.tmp.{os.getpid()}"
            if rt_staging.exists():
                shutil.rmtree(rt_staging)
            try:
                if local_rt:
                    rt_archive = Path(local_rt)
                    print(f"[tsfg-sdk] Using local runtime-targets archive: {rt_archive}")
                    actual_rt_sha = local_rt_sha or sha256_file(rt_archive)
                else:
                    if not tmp_download_dir:
                        tmp_download_dir = tempfile.mkdtemp(prefix="tsfg_sdk_dl_")
                    rt_archive = Path(tmp_download_dir) / rt_asset_name
                    rt_url, rt_is_gh = build_download_url(args.version, rt_asset_name)
                    actual_rt_sha = download_and_hash(
                        rt_url, rt_archive, rt_is_gh, args.version, rt_asset_name
                    )

                if expected_rt_sha:
                    exp_rt_norm = strip_sha256_prefix(expected_rt_sha)
                    if actual_rt_sha != exp_rt_norm:
                        print(
                            f"[tsfg-sdk] ERROR: runtime-targets SHA-256 mismatch!\n"
                            f"  expected: {exp_rt_norm}\n"
                            f"  actual:   {actual_rt_sha}",
                            file=sys.stderr,
                        )
                        return 1
                    print(f"[tsfg-sdk] runtime-targets SHA-256 verified: {actual_rt_sha}")
                else:
                    print(f"[tsfg-sdk] runtime-targets SHA-256 computed (unpinned): {actual_rt_sha}")

                extract_archive(rt_archive, rt_staging)
                normalize_top_level(rt_staging)
                rt_ok, rt_err, actual_rt_manifest_sha = verify_rt_tree(
                    rt_staging, expected_manifest=expected_rt_manifest_sha
                )
                if not rt_ok:
                    print(
                        f"[tsfg-sdk] ERROR: Unpacked runtime-targets verification failed: {rt_err}",
                        file=sys.stderr,
                    )
                    return 1
                atomic_activate(rt_staging, rt_out_dir)
                write_stamp(
                    output_dir=rt_out_dir,
                    version=args.version,
                    plat="multi",
                    asset=rt_asset_name,
                    archive_sha256=actual_rt_sha,
                    manifest_sha256=actual_rt_manifest_sha,
                )
                print(f"[tsfg-sdk] Installed runtime-targets ({args.version}) to {rt_out_dir}")
            finally:
                if rt_staging.exists():
                    shutil.rmtree(rt_staging, ignore_errors=True)

        return 0
    except Exception as e:
        print(f"[tsfg-sdk] ERROR: {e}", file=sys.stderr)
        return 1
    finally:
        if staging_dir.exists():
            shutil.rmtree(staging_dir, ignore_errors=True)
        if tmp_download_dir and os.path.exists(tmp_download_dir):
            shutil.rmtree(tmp_download_dir, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
