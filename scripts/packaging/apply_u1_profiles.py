"""Apply fork-specific settings to the staged Snapmaker vendor profiles."""
import json
import sys
from pathlib import Path


def load(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def write(path, value):
    path.write_text(json.dumps(value, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")


def main(destination):
    machines = destination / "Snapmaker/machine"
    common = machines / "fdm_U1.json"
    printer = load(common)
    printer.update(supports_esp32_timelapse="1", esp32_timelapse_gcode="ESP_TIMELAPSE_SHOT",
                   esp32_timelapse_park_x="250", esp32_timelapse_park_y="240",
                   esp32_timelapse_travel_speed="18000", esp32_timelapse_dwell_ms="2000")
    write(common, printer)
    for path in machines.glob("Snapmaker U1 (* nozzle).json"):
        preset = load(path)
        lines = preset["before_layer_change_gcode"].splitlines()
        index = lines.index("TIMELAPSE_TAKE_FRAME")
        lines[index:index + 1] = ["{if timelapse_type != 2}", lines[index], "{endif}"]
        preset["before_layer_change_gcode"] = "\n".join(lines)
        write(path, preset)
    process = destination / "Snapmaker/process"
    common = process / "fdm_process_common.json"
    write(common, dict(load(common), timelapse_type="2"))
    manifest = destination / "Snapmaker.json"
    vendor = load(manifest)
    for path in sorted((Path(__file__).resolve().parents[2] / "resources/u1-process-presets").glob("*.json")):
        preset = load(path)
        (process / path.name).write_bytes(path.read_bytes())
        vendor["process_list"].append({"name": preset["name"], "sub_path": "process/" + path.name})
    write(manifest, vendor)


if __name__ == "__main__":
    main(Path(sys.argv[1]))
