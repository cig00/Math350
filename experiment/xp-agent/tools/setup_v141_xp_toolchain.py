#!/usr/bin/env python3
"""
Portable user-space setup script for Microsoft's official v141_xp C/C++ toolset
(MSVC 14.16 HostX64->TargetX86 + Windows 7.1A XP SDK + Universal CRT 10.0.10240.0).

Downloads official signed payloads from Microsoft's Visual Studio 2022 release
manifest (https://aka.ms/vs/17/release/channel), verifies SHA-256 digests, and
extracts .vsix (ZIP) and .msi/.cab (via lessmsi) into %LOCALAPPDATA%/EMLab_v141_xp
without requiring Administrator / UAC elevation.
"""

import hashlib
import json
import os
import shutil
import subprocess
import sys
import urllib.parse
import urllib.request
import zipfile
from pathlib import Path

CHANNEL_URL = "https://aka.ms/vs/17/release/channel"

REQUIRED_PACKAGES = [
    ("Microsoft.VisualC.14.16.Tools.HostX64.TargetX64", "x64"),
    ("Microsoft.VisualC.14.16.Tools.HostX64.TargetX64.Resources", "x64"),
    ("Microsoft.VisualC.14.16.Tools.HostX64.TargetX86", "x64"),
    ("Microsoft.VisualC.14.16.Tools.HostX64.TargetX86.Resources", "x64"),
    ("Microsoft.VisualC.14.16.CRT.Headers", ""),
    ("Microsoft.VisualC.14.16.CRT.x86.Desktop", ""),
    ("Microsoft.VisualC.14.16.CRT.Redist.X64", ""),
    ("Microsoft.VisualStudio.VC.MSBuild.v150.x86.v141_xp", ""),
    ("Microsoft.Windows.XPSupport.Msi", "x86"),
    ("Microsoft.Windows.UniversalCRT.HeadersLibsSources.Msi", ""),
]


def find_lessmsi() -> str:
    found = shutil.which("lessmsi")
    if found:
        return found
    winget_root = Path(os.environ.get("LOCALAPPDATA", "")) / "Microsoft" / "WinGet" / "Packages"
    if winget_root.exists():
        for p in winget_root.rglob("lessmsi.exe"):
            return str(p)
    raise RuntimeError("lessmsi.exe not found. Install via: winget install --id activescott.lessmsi --scope user --skip-dependencies")


def download_verified(url: str, dest: Path, expected_sha256: str) -> None:
    dest.parent.mkdir(parents=True, exist_ok=True)
    if dest.exists():
        h = hashlib.sha256(dest.read_bytes()).hexdigest()
        if h.lower() == expected_sha256.lower():
            return
    print(f"  Downloading {dest.name} ...", flush=True)
    urllib.request.urlretrieve(url, str(dest))
    h = hashlib.sha256(dest.read_bytes()).hexdigest()
    if expected_sha256 and h.lower() != expected_sha256.lower():
        raise RuntimeError(f"SHA256 mismatch for {dest.name}: got {h}, expected {expected_sha256}")


def extract_vsix(vsix_path: Path, out_root: Path) -> None:
    with zipfile.ZipFile(vsix_path, "r") as zf:
        for member in zf.infolist():
            name = urllib.parse.unquote(member.filename).replace("\\", "/")
            if not name.startswith("Contents/"):
                continue
            rel = name[len("Contents/"):]
            if not rel or rel.endswith("/"):
                continue
            target = out_root / rel
            target.parent.mkdir(parents=True, exist_ok=True)
            with zf.open(member) as src, open(target, "wb") as dst:
                shutil.copyfileobj(src, dst)


def extract_msi(lessmsi_exe: str, msi_path: Path, out_dir: Path) -> None:
    out_dir.mkdir(parents=True, exist_ok=True)
    cmd = [lessmsi_exe, "x", str(msi_path), str(out_dir) + "\\"]
    res = subprocess.run(cmd, capture_output=True, text=True)
    if res.returncode != 0:
        raise RuntimeError(f"lessmsi failed on {msi_path.name}: {res.stdout}\n{res.stderr}")


def main() -> int:
    install_root = Path(os.environ["LOCALAPPDATA"]) / "EMLab_v141_xp"
    cache_dir = install_root / "_downloads"
    sdk_root = install_root / "sdk_extract"
    vsix_root = install_root / "vs"

    lessmsi_exe = find_lessmsi()
    print(f"Using lessmsi: {lessmsi_exe}")
    print(f"Target toolchain root: {install_root}", flush=True)

    ch = json.loads(urllib.request.urlopen(CHANNEL_URL).read())
    cat_url = [
        i["payloads"][0]["url"]
        for i in ch["channelItems"]
        if i["id"] == "Microsoft.VisualStudio.Manifests.VisualStudio"
    ][0]
    print("Fetching Visual Studio package catalog ...", flush=True)
    cat = json.loads(urllib.request.urlopen(cat_url).read())

    matched = {}
    for pkg in cat["packages"]:
        pid = pkg.get("id", "")
        chip = pkg.get("chip", "")
        lang = pkg.get("language", "")
        if lang not in ("", "en-US", "neutral"):
            continue
        for req_id, req_chip in REQUIRED_PACKAGES:
            if pid.lower() == req_id.lower() and (not req_chip or chip.lower() == req_chip.lower()):
                matched[(req_id, req_chip)] = pkg

    for key in REQUIRED_PACKAGES:
        if key not in matched:
            raise RuntimeError(f"Package not found in VS manifest: {key}")

    for (req_id, req_chip), pkg in matched.items():
        ptype = pkg.get("type", "")
        pkg_cache = cache_dir / req_id
        print(f"\n[{ptype}] {req_id} (chip={req_chip or 'neutral'})", flush=True)
        downloaded_files = []
        for pl in pkg.get("payloads", []):
            fname = pl["fileName"].replace("\\", "/").split("/")[-1]
            dest = pkg_cache / fname
            download_verified(pl["url"], dest, pl.get("sha256", ""))
            downloaded_files.append(dest)

        if ptype.lower() == "vsix":
            for f in downloaded_files:
                if f.suffix.lower() == ".vsix":
                    print(f"  Extracting VSIX {f.name} ...", flush=True)
                    extract_vsix(f, vsix_root)
        elif ptype.lower() == "msi":
            for f in downloaded_files:
                if f.suffix.lower() == ".msi":
                    sub_out = sdk_root / req_id
                    if not sub_out.exists():
                        print(f"  Extracting MSI {f.name} ...", flush=True)
                        extract_msi(lessmsi_exe, f, sub_out)

    # Copy x64 VC++ 14.16 host runtime DLLs next to HostX64/x86/cl.exe & link.exe
    # so the compiler runs cleanly even on machines without system-wide VC++ Redist.
    cl_exes = list(vsix_root.rglob("HostX64/x86/cl.exe"))
    if not cl_exes:
        cl_exes = list(vsix_root.rglob("cl.exe"))
    if not cl_exes:
        raise RuntimeError("cl.exe not found after extracting VSIX packages!")
    bin_dir = cl_exes[0].parent
    print(f"\nFound cl.exe at: {cl_exes[0]}")

    redist_dlls = list(vsix_root.rglob("x64/Microsoft.VC141.CRT/*.dll"))
    host_x64_dir = bin_dir.parent / "x64"
    for dll in redist_dlls:
        shutil.copy2(dll, bin_dir / dll.name)
        if host_x64_dir.exists():
            shutil.copy2(dll, host_x64_dir / dll.name)
        print(f"  Staged host runtime DLL -> {bin_dir / dll.name}")

    # Locate key include & lib directories and save toolchain_paths.json
    msvc_ver_dir = bin_dir.parent.parent.parent  # VC/Tools/MSVC/14.16.xxxxx
    msvc_inc = msvc_ver_dir / "include"
    msvc_lib_x86 = msvc_ver_dir / "lib" / "x86"

    xp_inc_candidates = list(sdk_root.rglob("v7.1A/Include"))
    xp_lib_candidates = list(sdk_root.rglob("v7.1A/Lib"))
    rc_candidates = list(sdk_root.rglob("RC.Exe")) + list(sdk_root.rglob("rc.exe"))

    ucrt_inc_candidates = [p.parent for p in sdk_root.rglob("corecrt.h")]
    ucrt_lib_candidates = [p.parent for p in sdk_root.rglob("x86/libucrt.lib")]

    info = {
        "install_root": str(install_root),
        "bin_dir": str(bin_dir),
        "host_x64_dir": str(bin_dir.parent / "x64"),
        "cl_exe": str(bin_dir / "cl.exe"),
        "link_exe": str(bin_dir / "link.exe"),
        "dumpbin_exe": str(bin_dir / "dumpbin.exe"),
        "rc_exe": str(rc_candidates[0]) if rc_candidates else "",
        "include_dirs": [
            str(msvc_inc),
            str(ucrt_inc_candidates[0]) if ucrt_inc_candidates else "",
            str(xp_inc_candidates[0]) if xp_inc_candidates else "",
        ],
        "lib_dirs": [
            str(msvc_lib_x86),
            str(ucrt_lib_candidates[0]) if ucrt_lib_candidates else "",
            str(xp_lib_candidates[0]) if xp_lib_candidates else "",
        ],
    }
    manifest_out = install_root / "toolchain_paths.json"
    manifest_out.write_text(json.dumps(info, indent=2), encoding="utf-8")
    print("\nSaved toolchain configuration:")
    print(json.dumps(info, indent=2))
    return 0


if __name__ == "__main__":
    sys.exit(main())
