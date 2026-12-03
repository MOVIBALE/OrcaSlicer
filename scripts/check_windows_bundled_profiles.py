"""Exercise the installed desktop preset updater under Windows manifest sharing modes.

Requires pywin32 and pefile. Supply a new output directory and the historical
Gate-1 vendor cache. All desktop launches use isolated data and software Mesa.
"""
import argparse
import ctypes
from ctypes import wintypes
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import time

import pefile
import win32api
import win32event
import win32file
import win32process
import win32security

from check_u1_timelapse_bundle import measure, resolve, write, write_cube


def low_token():
    token = win32security.OpenProcessToken(win32api.GetCurrentProcess(),
                                            win32security.TOKEN_DUPLICATE | win32security.TOKEN_QUERY)
    low = win32security.DuplicateTokenEx(token, win32security.SecurityImpersonation,
                                         win32security.TOKEN_ALL_ACCESS, win32security.TokenPrimary)
    class Label(ctypes.Structure):
        _fields_ = [("sid", ctypes.c_void_p), ("attributes", wintypes.DWORD)]
    sid = ctypes.c_void_p()
    adv = ctypes.WinDLL("advapi32", use_last_error=True)
    if not adv.ConvertStringSidToSidW("S-1-16-4096", ctypes.byref(sid)):
        raise ctypes.WinError(ctypes.get_last_error())
    try:
        label = Label(sid, 32)  # SE_GROUP_INTEGRITY
        if not adv.SetTokenInformation(wintypes.HANDLE(int(low)), 25, ctypes.byref(label),
                                       ctypes.sizeof(label) + adv.GetLengthSid(sid)):
            raise ctypes.WinError(ctypes.get_last_error())
    finally:
        ctypes.windll.kernel32.LocalFree(sid)
    return low


def startup(exe, data, env, token, revision):
    def log_files():
        return {f: f.read_text(encoding="utf8", errors="replace") for f in (data / "log").glob("*.0")}
    previous = log_files()
    info = win32process.STARTUPINFO()
    info.dwFlags, info.wShowWindow = 1, 0
    args = [str(exe), "--sw-renderer", "--datadir", str(data)]
    handle, thread, pid, _ = win32process.CreateProcessAsUser(
        token, str(exe), subprocess.list2cmdline(args), None, None, False,
        win32process.CREATE_UNICODE_ENVIRONMENT | subprocess.CREATE_NO_WINDOW, env, env["TEMP"], info)
    thread.Close()
    marker = data / "printers/version.txt"  # Installed in the constructor after bundled vendor sync.
    try:
        deadline = time.monotonic() + 60
        while time.monotonic() < deadline:
            logs = "\n".join(text.removeprefix(previous.get(path, "")) for path, text in log_files().items())
            fatal = "OnInit Got Fatal error" in logs
            if marker.is_file() or fatal or win32event.WaitForSingleObject(handle, 50) == 0:
                break
        else:
            raise TimeoutError(f"Desktop startup did not reach either checkpoint in {data}")
        row = dict(argv=args, pid=pid, passed_updater=marker.is_file(), fatal=fatal,
                   snapmaker_install_failed="Could not install bundled profiles for Snapmaker" in logs)
        if revision and row["passed_updater"]:
            dll = exe.parent / "Snapmaker_Orca.dll"
            offset = dll.read_bytes().index(revision.encode("ascii") + b"\0")
            with pefile.PE(str(dll), fast_load=True) as pe:
                rva = pe.get_rva_from_offset(offset)
            module = next(m for m in win32process.EnumProcessModules(handle)
                          if Path(win32process.GetModuleFileNameEx(handle, m)) == dll)
            actual = win32process.ReadProcessMemory(handle, module + rva, len(revision) + 1)
            assert actual == revision.encode("ascii") + b"\0"
            row.update(runtime_revision=revision, dll=str(dll), rva=hex(rva))
        return row
    finally:
        if win32process.GetExitCodeProcess(handle) == 259:
            win32process.TerminateProcess(handle, 0)
            win32event.WaitForSingleObject(handle, 5000)
        handle.Close()


def tree(root, vendor):
    files = [root / (vendor + ".json"), *(root / vendor).rglob("*.json")]
    return {f.relative_to(root).as_posix(): hashlib.sha256(f.read_bytes()).hexdigest() for f in files}


def native_slice(exe, data, out, env, cube):
    out.mkdir()
    profiles = data / "system"
    machine = resolve(profiles, "Snapmaker", "machine", "Snapmaker U1 (0.4 nozzle)")
    process = resolve(profiles, "Snapmaker", "process", machine["default_print_profile"])
    filament = resolve(profiles, "Snapmaker", "filament", machine["default_filament_profile"][0])
    for name, profile in (("machine", machine), ("process", process), ("filament", filament)):
        write(out / (name + ".json"), profile)
    args = list(map(str, [exe, "--sw-renderer", "--datadir", data, "--slice", "0", "--outputdir", out,
                          "--load-settings", str(out / "machine.json") + ";" + str(out / "process.json"),
                          "--load-filaments", out / "filament.json", cube]))
    with (out / "cli.log").open("wb") as log:
        subprocess.run(args, cwd=out, env=env, stdout=log, stderr=subprocess.STDOUT, check=True)
    row = measure(out / "plate_1.gcode")
    assert row["layers"] == row["frame"] == 135 and row["start"] == row["stop"] == 1
    assert row["esp"] == row["esp_wait_ms"] == 0 and row["all_waits"] == []
    write(out / "argv.json", args)
    return row


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ("package", "stock-profiles", "gate1-profiles", "output"):
        parser.add_argument("--" + arg, type=Path, required=True)
    parser.add_argument("--revision", help="Expected full build SHA for the loaded desktop DLL")
    args = parser.parse_args()
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=False)
    subprocess.run(["icacls", str(out), "/setintegritylevel", "(OI)(CI)L"], check=True)
    temp = out / "env"
    temp.mkdir()
    env = dict(os.environ)
    for key in ("TEMP", "TMP", "APPDATA", "LOCALAPPDATA", "USERPROFILE", "HOME", "WEBVIEW2_USER_DATA_FOLDER",
                "XDG_CACHE_HOME", "MESA_SHADER_CACHE_DIR"):
        env[key] = str(temp)
    env.update(LIBGL_ALWAYS_SOFTWARE="1", GALLIUM_DRIVER="llvmpipe", LP_NUM_THREADS="2", OMP_NUM_THREADS="4",
               WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS="--disable-gpu --disable-gpu-compositing", SENTRY_DSN="")
    process = win32api.GetCurrentProcess()
    available, _ = win32process.GetProcessAffinityMask(process)
    selected = [1 << bit for bit in range(available.bit_length()) if available & (1 << bit)][:4]
    win32process.SetProcessAffinityMask(process, sum(selected))
    token = low_token()
    exe = args.package.resolve() / "snapmaker-orca.exe"
    packaged = exe.parent / "resources/profiles"
    cube = out / "cube27.stl"
    write_cube(cube)
    shared = win32file.FILE_SHARE_READ | win32file.FILE_SHARE_WRITE
    library = "OrcaFilamentLibrary"
    gate1 = args.gate1_profiles.resolve()
    cases = (("fresh", None, None, None), ("stock", args.stock_profiles.resolve(), None, None),
             ("gate1", gate1, None, None), ("library-current", packaged, library, shared),
             ("gate1-shared-write", gate1, "Snapmaker", shared),
             ("gate1-shared-read", gate1, "Snapmaker", win32file.FILE_SHARE_READ),
             ("gate1-exclusive", gate1, "Snapmaker", 0))
    expected = tree(packaged, "Snapmaker")
    results = {}
    for name, source, locked, share in cases:
        data = out / name
        system = data / "system"
        system.mkdir(parents=True)
        if source:
            for vendor in (("Snapmaker", library) if locked == library else ("Snapmaker",)):
                shutil.copy2(source / (vendor + ".json"), system)
                shutil.copytree(source / vendor, system / vendor)
        before = tree(system, "Snapmaker") if source else {}
        row = dict(initial_files=len(before), initial_manifest=before.get("Snapmaker.json"), share=share)
        index = system / (str(locked) + ".json")
        if locked == library:
            witness = next((system / library).rglob("*.json"))
            stamps = [p.stat().st_mtime_ns for p in (index, witness)]
        held = (win32file.CreateFile(str(index), win32file.GENERIC_READ, share, None,
                                     win32file.OPEN_EXISTING, 0, None) if locked else None)
        try:
            row["startup"] = startup(exe, data, env, token, args.revision)
        finally:
            if held is not None:
                held.Close()
        after = tree(system, "Snapmaker")
        debris = [p.name for p in system.iterdir() if p.suffix in (".new", ".old")]
        row["pending_after_startup"] = debris
        row["tree_after_startup_sha256"] = hashlib.sha256(json.dumps(after, sort_keys=True).encode()).hexdigest()
        row["tree_before_startup_sha256"] = hashlib.sha256(json.dumps(before, sort_keys=True).encode()).hexdigest()
        assert not debris, (name, debris)
        if locked == library:
            row["library_untouched"] = tree(system, library) == tree(packaged, library) and stamps == [
                p.stat().st_mtime_ns for p in (index, witness)]
            assert row["library_untouched"]
        if name in ("gate1-exclusive", "gate1-shared-read"):
            row["old_cache_intact"] = after == before
            assert row["old_cache_intact"] and not row["startup"]["passed_updater"]
            assert row["startup"]["fatal"] and row["startup"]["snapmaker_install_failed"], row
            row["retry"] = startup(exe, data, env, token, args.revision)
            assert row["retry"]["passed_updater"] and not row["retry"]["fatal"]
            after = tree(system, "Snapmaker")
        else:
            assert row["startup"]["passed_updater"] and not row["startup"]["fatal"], (name, row)
        assert after == expected and not any(p.suffix in (".new", ".old") for p in system.iterdir())
        row.update(deployed_files=len(after), deployed_manifest=after["Snapmaker.json"],
                   version=json.loads((system / "Snapmaker.json").read_bytes())["version"])
        row["slice"] = native_slice(exe, data, out / (name + "-slice"), env, cube)
        results[name] = row
        write(out / "results.json", results)
        print(name, row["version"], row["deployed_files"], row["slice"]["esp"], flush=True)


if __name__ == "__main__":
    main()
