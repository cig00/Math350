#!/usr/bin/env python3
"""
Builds EMLabAgent.exe targeting 32-bit Windows XP Service Pack 3 (NT 5.01 x86)
using Microsoft's v141_xp toolset (MSVC 14.16 + Windows 7.1A SDK + static /MT CRT).

Automatically supports either:
  1. System-installed Visual Studio v141_xp toolset, OR
  2. Portable user-space v141_xp configured via tools/setup_v141_xp_toolchain.py
     in %LOCALAPPDATA%/EMLab_v141_xp.
"""

import json
import os
import subprocess
import sys
from pathlib import Path

PROJECT_DIR = Path(__file__).resolve().parent
SRC_DIR = PROJECT_DIR / "src"
BUILD_DIR = PROJECT_DIR / "build"
OUT_EXE = PROJECT_DIR / "EMLabAgent.exe"

CPP_SOURCES = [
    "json_utils.cpp",
    "config_manager.cpp",
    "sys_monitor.cpp",
    "proc_runner.cpp",
    "workload_engine.cpp",
    "experiment_controller.cpp",
    "net_server.cpp",
    "poll_client.cpp",
    "gui_main.cpp",
]


def load_toolchain() -> dict:
    manifest = Path(os.environ.get("LOCALAPPDATA", "")) / "EMLab_v141_xp" / "toolchain_paths.json"
    if not manifest.exists():
        print("Toolchain manifest not found; running tools/setup_v141_xp_toolchain.py ...", flush=True)
        setup_script = PROJECT_DIR / "tools" / "setup_v141_xp_toolchain.py"
        rc = subprocess.call([sys.executable, str(setup_script)])
        if rc != 0 or not manifest.exists():
            raise RuntimeError("Failed to provision v141_xp toolchain")
    return json.loads(manifest.read_text(encoding="utf-8"))


def main() -> int:
    tc = load_toolchain()
    BUILD_DIR.mkdir(parents=True, exist_ok=True)

    env = os.environ.copy()
    rc_dir = str(Path(tc["rc_exe"]).parent) if tc.get("rc_exe") else ""
    host_x64_dir = tc.get("host_x64_dir", str(Path(tc["bin_dir"]).parent / "x64"))
    env["PATH"] = ";".join([p for p in [tc["bin_dir"], host_x64_dir, rc_dir, env.get("PATH", "")] if p])
    env["INCLUDE"] = ";".join([p for p in tc["include_dirs"] if p])
    env["LIB"] = ";".join([p for p in tc["lib_dirs"] if p])

    # 1. Compile Win32 resources (XP visual-style manifest + version info)
    res_file = BUILD_DIR / "app.res"
    if tc.get("rc_exe") and Path(tc["rc_exe"]).exists():
        rc_cmd = [
            tc["rc_exe"],
            "/nologo",
            "/D_USING_V110_SDK71_",
            "/fo", str(res_file),
            str(SRC_DIR / "app.rc"),
        ]
        print("[1/3] Compiling Win32 resources (RC.Exe v7.1A) ...", flush=True)
        r = subprocess.run(rc_cmd, cwd=str(SRC_DIR), env=env)
        if r.returncode != 0:
            return r.returncode
    else:
        res_file = None

    # 2. Compile C++ sources with v141_xp flags:
    #    /MT                  -> Static C/C++ runtime (zero external VC++ Redist DLLs)
    #    /D_USING_V110_SDK71_ -> Official v141_xp Windows 7.1A SDK selector
    #    /DWINVER=0x0501      -> Strict Windows XP API surface
    #    /D_WIN32_WINNT=0x0501
    #    /Zc:threadSafeInit-  -> XP-safe static initialization (no Vista+ dynamic TLS)
    #    /arch:IA32           -> Pure 32-bit i686 x87 code (runs even on pre-SSE2 Pentium III / Athlon XP)
    #    /O2 /GL /EHsc /W4
    obj_files = []
    cl_cmd = [
        tc["cl_exe"],
        "/nologo",
        "/c",
        "/MT",
        "/O2",
        "/Os",
        "/GL",
        "/EHsc",
        "/W4",
        "/Zc:threadSafeInit-",
        "/arch:IA32",
        "/D_USING_V110_SDK71_",
        "/DWINVER=0x0501",
        "/D_WIN32_WINNT=0x0501",
        "/DNTDDI_VERSION=0x05010300",
        "/DUNICODE",
        "/D_UNICODE",
        f"/Fo{BUILD_DIR}\\",
    ] + [str(SRC_DIR / src) for src in CPP_SOURCES]

    print("[2/3] Compiling C++ translation units (MSVC 14.16 v141_xp x86) ...", flush=True)
    r = subprocess.run(cl_cmd, cwd=str(PROJECT_DIR), env=env)
    if r.returncode != 0:
        return r.returncode

    for src in CPP_SOURCES:
        obj_files.append(str(BUILD_DIR / (Path(src).stem + ".obj")))

    # 3. Link 32-bit Windows XP PE executable with Subsystem 5.01
    link_cmd = [
        tc["link_exe"],
        "/NOLOGO",
        "/LTCG",
        "/OPT:REF",
        "/OPT:ICF",
        "/INCREMENTAL:NO",
        "/DYNAMICBASE",
        "/NXCOMPAT",
        "/MACHINE:X86",
        "/SUBSYSTEM:WINDOWS,5.01",
        "/NODEFAULTLIB:OLDNAMES.lib",
        f"/OUT:{OUT_EXE}",
    ] + obj_files

    if res_file and res_file.exists():
        link_cmd.append(str(res_file))

    link_cmd += [
        "kernel32.lib",
        "user32.lib",
        "gdi32.lib",
        "advapi32.lib",
        "shell32.lib",
        "comctl32.lib",
        "ws2_32.lib",
    ]

    print("[3/3] Linking standalone 32-bit Windows XP executable (Subsystem 5.01) ...", flush=True)
    r = subprocess.run(link_cmd, cwd=str(PROJECT_DIR), env=env)
    if r.returncode != 0:
        return r.returncode

    size_kb = OUT_EXE.stat().st_size / 1024.0
    print(f"\nSUCCESS: Built {OUT_EXE} ({size_kb:.1f} KB)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
