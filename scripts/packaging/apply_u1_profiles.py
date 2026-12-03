"""Stage the U1 process presets and the optional ESP32 Timelapse Box profiles."""
import json
import sys
from pathlib import Path


def load(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def write(path, value):
    path.write_text(json.dumps(value, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")


def external_name(name):
    return name.replace("Snapmaker U1", "Snapmaker U1 ESP32") if "Snapmaker U1" in name else name + "_esp32"


def guard_camera_command(template, command):
    # Legacy vendor end G-code uses escaped line breaks. Preserve its encoding.
    newline = "\n" if "\n" in template else r"\n"
    lines = template.split(newline)
    index = lines.index(command)
    guard = "{if timelapse_type != 2}"
    if index == 0 or lines[index - 1] != guard:
        lines[index:index + 1] = [guard, command, "{endif}"]
    return newline.join(lines)


def main(destination):
    manifest = destination / "Snapmaker.json"
    vendor = load(manifest)
    # The desktop updater compares this four-part vendor version before loading system presets.
    # A new pinned upstream version needs an explicitly reviewed overlay revision.
    if vendor["version"] not in ("02.03.09.00", "02.03.09.01"):
        raise ValueError(f"Unexpected Snapmaker vendor version {vendor['version']}")
    vendor["version"] = "02.03.09.01"
    root = destination / "Snapmaker"

    def register(kind, profile):
        name = profile["name"]
        sub_path = f"{kind}/{name}.json"
        write(root / sub_path, profile)
        entries = vendor[kind + "_list"]
        if not any(entry["name"] == name for entry in entries):
            entries.append({"name": name, "sub_path": sub_path})

    for path in sorted((Path(__file__).resolve().parents[2] / "resources/u1-process-presets").glob("*.json")):
        register("process", load(path))

    # Native U1 uses the vendor's Traditional lifecycle. Each external process
    # follows the equivalent process chain down to a root with Off as its default.
    process_root = "fdm_process_U1"
    process_names = {}
    for entry in list(vendor["process_list"]):
        path = root / entry["sub_path"]
        profile = load(path)
        name = profile["name"]
        parent = profile.get("inherits", "")
        if "U1 ESP32" in name or name.endswith("_esp32"):
            continue
        if name == process_root:
            profile["timelapse_type"] = "0"
            write(path, profile)
            external = dict(type="process", inherits=name, instantiation="false", timelapse_type="2", **{"from": "system"})
        elif parent.startswith(process_root):
            external = dict(profile, inherits=external_name(parent))
            if profile.get("instantiation") == "true":
                process_names[name] = name
                for alias in profile.get("renamed_from", "").split(";"):
                    if alias:
                        process_names[alias] = name
            external.pop("renamed_from", None)
            if "compatible_printers" in profile:
                external["compatible_printers"] = [external_name(p) for p in profile["compatible_printers"]]
            if "setting_id" in profile:
                external["setting_id"] = profile["setting_id"] + "_ESP32"
        else:
            continue
        external["name"] = external_name(name)
        register("process", external)

    machines = root / "machine"
    external_machines = {}
    for path in sorted(machines.glob("Snapmaker U1 (* nozzle).json")):
        printer = load(path)
        name = printer["name"]
        for key, command in (("machine_start_gcode", "TIMELAPSE_START"),
                             ("before_layer_change_gcode", "TIMELAPSE_TAKE_FRAME"),
                             ("machine_end_gcode", "TIMELAPSE_STOP")):
            printer[key] = guard_camera_command(printer[key], command)
        default_process = process_names[printer["default_print_profile"]]
        printer["default_print_profile"] = default_process
        write(path, printer)
        external_machines[name] = external_name(name)
        register("machine", {
            "type": "machine", "from": "system", "instantiation": "true",
            "name": external_name(name), "inherits": name, "setting_id": printer["setting_id"] + "_ESP32",
            "printer_model": printer["printer_model"], "printer_variant": printer["printer_variant"],
            "default_print_profile": external_name(default_process), "supports_esp32_timelapse": "1",
            "esp32_timelapse_gcode": "ESP_TIMELAPSE_SHOT", "esp32_timelapse_park_x": "250",
            "esp32_timelapse_park_y": "240", "esp32_timelapse_travel_speed": "18000", "esp32_timelapse_dwell_ms": "2000",
        })

    for entry in vendor["filament_list"]:
        path = root / entry["sub_path"]
        filament = load(path)
        printers = filament.get("compatible_printers", [])
        additions = [external_machines[p] for p in printers if p in external_machines and external_machines[p] not in printers]
        if additions:
            filament["compatible_printers"] = printers + additions
            write(path, filament)
    write(manifest, vendor)


if __name__ == "__main__":
    main(Path(sys.argv[1]))
