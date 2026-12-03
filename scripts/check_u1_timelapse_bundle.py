"""Slice a 27 mm cube with installed vendor presets and verify camera commands."""
import argparse
import hashlib
import json
import os
import re
import struct
import subprocess
from pathlib import Path


def read(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def write(path, value):
    path.write_text(json.dumps(value, ensure_ascii=False, indent=2), encoding="utf-8")


def resolve(root, vendor, kind, name, fallback=None):
    dirs = [root / vendor / kind, root / vendor / kind / "base",
            (fallback or root) / "OrcaFilamentLibrary" / kind]
    path = next((d / (name + ".json") for d in dirs if (d / (name + ".json")).is_file()), None)
    if path is None:
        raise FileNotFoundError(name)
    value = read(path)
    parent = value.pop("inherits", "")
    if parent:
        return {**resolve(root, vendor, kind, parent, fallback), **value}
    return value


def inspect_chains(profiles):
    vendor = read(profiles / "Snapmaker.json")
    processes = {entry["name"]: read(profiles / "Snapmaker" / entry["sub_path"]) for entry in vendor["process_list"]}
    rows = []
    for name, leaf in processes.items():
        if leaf.get("instantiation") != "true" or "Snapmaker U1" not in name:
            continue
        chain = [name]
        while parent := processes[chain[-1]].get("inherits"):
            assert parent not in chain, chain
            chain.append(parent)
        mode_source = next(item for item in chain if "timelapse_type" in processes[item])
        external = "Snapmaker U1 ESP32" in name
        assert mode_source == ("fdm_process_U1_esp32" if external else "fdm_process_U1"), chain
        assert processes[mode_source]["timelapse_type"] == ("2" if external else "0"), chain
        assert all(("Snapmaker U1 ESP32" in p) == external for p in leaf["compatible_printers"]), name
        rows.append({"process": name, "chain": chain, "default_mode": processes[mode_source]["timelapse_type"]})
    native = {r["process"] for r in rows if r["default_mode"] == "0"}
    external = {r["process"].replace("Snapmaker U1 ESP32", "Snapmaker U1") for r in rows if r["default_mode"] == "2"}
    assert len(native) >= 20 and native == external
    return rows


def write_cube(path):
    vertices = [(x * 27, y * 27, z * 27) for z in (0, 1) for y in (0, 1) for x in (0, 1)]
    faces = [(0, 2, 3, 1), (4, 5, 7, 6), (0, 1, 5, 4), (2, 6, 7, 3), (0, 4, 6, 2), (1, 3, 7, 5)]
    with path.open("wb") as stream:
        stream.write(bytes(80) + struct.pack("<I", 12))
        for a, b, c, d in faces:
            for i, j, k in [(a, b, c), (a, c, d)]:
                stream.write(struct.pack("<12fH", 0, 0, 0, *vertices[i], *vertices[j], *vertices[k], 0))


def measure(path):
    data = path.read_bytes()
    lines = data.decode("utf-8").splitlines()
    commands = [line.partition(";")[0].strip() for line in lines]
    shots = [i for i, cmd in enumerate(commands) if cmd == "ESP_TIMELAPSE_SHOT"]
    waits = []
    for i in shots:
        sync = i - 1
        while sync >= 0 and commands[sync] in ("G90", "SAVE_GCODE_STATE NAME=ESP32_TIMELAPSE_SMOOTH"):
            sync -= 1
        assert sync >= 0 and commands[sync] == "M400" and re.fullmatch(r"G4 P\d+", commands[i + 1]), i
        waits.append(int(commands[i + 1][4:]))
    assert all(ms >= 2000 for ms in waits)
    assert not any(c in ("CYBERBRICK_SHOT", "ESP32_TIMELAPSE_SHOT") for c in commands)
    return dict(layers=sum(l in (";LAYER_CHANGE", "; CHANGE_LAYER") for l in lines), esp=len(shots),
                start=commands.count("TIMELAPSE_START"), frame=commands.count("TIMELAPSE_TAKE_FRAME"),
                stop=commands.count("TIMELAPSE_STOP"), tower=lines.count("; WIPE_TOWER_START"),
                esp_wait_ms=sum(waits), all_waits=[c for c in commands if c.split(" ", 1)[0] == "G4"],
                progressive=sum("ESP_TIMELAPSE_PROGRESSIVE_BEGIN" in l for l in lines),
                final_frames=sum("kind=final_complete" in l for l in lines),
                detours=sum("Return to wipe tower" in l for l in lines),
                bambu_camera=sum(c.split(" ", 1)[0] == "M971" for c in commands),
                sha256=hashlib.sha256(data).hexdigest())


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--slicer", type=Path, required=True)
    parser.add_argument("--stock-profiles", type=Path, required=True, help="Path to the pinned Profiles submodule")
    parser.add_argument("--datadir", type=Path, help="Existing startup data directory with deployed system presets")
    parser.add_argument("--output", type=Path, required=True, help="New evidence directory")
    args = parser.parse_args()
    slicer = args.slicer.resolve()
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=False)
    temp = out / "tmp"
    temp.mkdir()
    datadir = args.datadir.resolve() if args.datadir else out / "data"
    profiles = datadir / "system" if args.datadir else slicer.parent / "resources/profiles"
    if args.datadir:
        if not (profiles / "Snapmaker.json").is_file():
            parser.error("--datadir must contain deployed system presets")
    else:
        datadir.mkdir()
    env = dict(os.environ, SENTRY_DSN="", LIBGL_ALWAYS_SOFTWARE="1", GALLIUM_DRIVER="llvmpipe",
               TEMP=str(temp), TMP=str(temp), LOCALAPPDATA=str(datadir), APPDATA=str(datadir))
    chains = inspect_chains(profiles)
    write(out / "inheritance.json", chains)
    machines = {}
    for diameter in ("0.2", "0.4", "0.6", "0.8"):
        for backend in ("Snapmaker U1", "Snapmaker U1 ESP32"):
            name = f"{backend} ({diameter} nozzle)"
            machine = resolve(profiles, "Snapmaker", "machine", name)
            default = machine["default_print_profile"]
            cap = machine.get("supports_esp32_timelapse", "0")
            assert cap == ("1" if backend.endswith("ESP32") else "0")
            assert name in resolve(profiles, "Snapmaker", "process", default)["compatible_printers"]
            machines[name] = dict(default_print_profile=default, capability=cap)
    write(out / "machines.json", machines)
    cube = out / "cube27.stl"
    write_cube(cube)
    cases = [("stock-default", None), ("native-default", None), ("native-off", "2"), ("native-mixed", None),
             ("external-default", None), ("external-off", "2"), ("external-traditional", "0"),
             ("external-smooth", "1"), ("external-multi-smooth", "1"), ("external-progressive", "3"),
             ("bambu-X1 Carbon", None), ("bambu-P1S", None), ("bambu-A1", None)]
    results = {}
    for case, mode in cases:
        dest = out / case
        dest.mkdir()
        root = args.stock_profiles.resolve() if case == "stock-default" else profiles
        if case.startswith("bambu-"):
            model = case.removeprefix("bambu-")
            series = "A1" if model == "A1" else "X1C"
            vendor = "BBL"
            machine_name = "Bambu Lab " + model + " 0.4 nozzle"
            process_name = "0.20mm Standard @BBL " + series
            filament_name = "Bambu PLA Basic @BBL " + series
        else:
            vendor = "Snapmaker"
            machine_name = ("Snapmaker U1 ESP32" if case.startswith("external") else "Snapmaker U1") + " (0.4 nozzle)"
            process_name = resolve(root, vendor, "machine", machine_name)["default_print_profile"]
            filament_name = resolve(root, vendor, "machine", machine_name)["default_filament_profile"][0]
        if case == "native-mixed":
            process_name = "0.10 Mixed Layer Outer Nozzle2 Inner Nozzle1 @Snapmaker U1"
        machine = resolve(root, vendor, "machine", machine_name)
        machine_overrides = {}
        if case == "native-mixed":
            machine_overrides["nozzle_diameter"] = ["0.4", "0.2", "0.4", "0.4"]
            machine.update(machine_overrides)
        process = resolve(root, vendor, "process", process_name)
        filament = resolve(root, vendor, "filament", filament_name, profiles)
        assert machine_name in process.get("compatible_printers", [machine_name])
        if vendor == "Snapmaker":
            assert machine_name in filament["compatible_printers"]
            assert (machine.get("supports_esp32_timelapse", "0") == "1") == case.startswith("external")
        overrides = {} if mode is None else {"timelapse_type": mode}
        if case == "external-multi-smooth":
            overrides.update(gcode_comments="1", outer_wall_filament="2", wall_filament="1",
                             sparse_infill_filament="1", solid_infill_filament="1")
        for kind, value in (("machine", machine), ("process", dict(process, **overrides)), ("filament", filament)):
            write(dest / (kind + ".json"), value)
        filaments = [str(dest / "filament.json")] * (2 if case in ("external-multi-smooth", "native-mixed") else 1)
        cmd = list(map(str, [slicer, "--sw-renderer", "--datadir", datadir, "--slice", "0", "--outputdir", dest,
                            "--load-settings", str(dest / "machine.json") + ";" + str(dest / "process.json"),
                            "--load-filaments", ";".join(filaments), cube]))
        with (dest / "cli.log").open("wb") as log:
            run = subprocess.run(cmd, cwd=dest, env=env, stdout=log, stderr=subprocess.STDOUT)
        write(dest / "argv.json", dict(command=cmd, exit=run.returncode, machine=machine_name, process=process_name,
                                       filament=filament_name, profile_root=str(root), process_overrides=overrides, machine_overrides=machine_overrides))
        run.check_returncode()
        row = measure(dest / "plate_1.gcode")
        assert row["layers"] == (270 if case == "native-mixed" else 135), (case, row)
        if case == "native-mixed":
            gcode = (dest / "plate_1.gcode").read_text(encoding="utf-8")
            assert process["mixed_nozzle_mode"] == "mixed_layer" and "; mixed_nozzle_mode = mixed_layer" in gcode
            assert all(re.search(rf"^T{tool}\s*(?:;.*)?$", gcode, re.MULTILINE) for tool in (0, 1))
        if case.startswith("bambu"):
            assert row["esp"] == row["esp_wait_ms"] == 0 and row["bambu_camera"] > 0, case
        else:
            enabled = case.startswith("external") and mode in ("0", "1", "3")
            native = enabled or case in ("stock-default", "native-default", "native-mixed")
            assert (row["start"], row["frame"], row["stop"]) == ((1, row["layers"], 1) if native else (0, 0, 0)), (case, row)
            assert row["esp"] == (300 if mode == "3" else 135 if enabled else 0), case
            if case != "native-mixed":  # Two-tool mixed printing can use its ordinary purge tower.
                assert (row["tower"] > 0) == (mode == "1"), case
            if mode == "3":
                assert (row["progressive"], row["final_frames"]) == (300, 1)
            if case == "external-multi-smooth":
                assert row["detours"] > 0
            if not enabled and case != "stock-default":
                assert row["all_waits"] == results["stock-default"]["all_waits"] and row["esp_wait_ms"] == 0
        results[case] = row
        print(case, row["start"], row["frame"], row["stop"], row["esp"], row["esp_wait_ms"], row["tower"], flush=True)
    write(out / "results.json", results)


if __name__ == "__main__":
    main()
