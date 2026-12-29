"""Compile a simulator-only copy from a disposable tools/build-firmware.sh stage."""

import argparse
import csv
from contextlib import ExitStack
from pathlib import Path
import shutil
import subprocess


def vectors():
    fixture = Path(__file__).resolve().parents[3] / "tests/fixtures/operating_profiles_commands.tsv"
    with fixture.open() as source:
        cases = [(int(row["command"]), False, row["status"], bytes.fromhex(row["tlv_hex"]))
                 for row in csv.DictReader(source, delimiter="\t")]
    # Group rejection first. Leave a nonempty rule and both context flags in NVS
    # so the next boot distinguishes Clear Away from Restore Night.
    yield 0, True, "UnsupportedAccess", cases[0][3]
    yield from cases
    for cmd in (3, 1):
        yield next(case for case in cases if case[0] == cmd and case[2] == "Success")


def exercise_code():
    rows = [[cmd, int(group), len(tlv), *tlv] for cmd, group, _, tlv in vectors()]
    data = ",\n".join("{" + ",".join(map(str, row)) + "}" for row in rows)
    return (f"static constexpr uint8_t vectors[][{max(map(len, rows))}] = {{{data}}};\n"
            "    descriptor_probe::exercise(vectors);")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--stage", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--exercise", action="store_true", help="Run the 3H setup commands and readback")
    mode.add_argument("--safe", action="store_true", help="Simulate an unreadable AutoCurve store")
    parser.add_argument("--particles", choices=("pm1", "pm10", "both"),
                        help="Override the remembered particle sensor capabilities at startup")
    args = parser.parse_args()
    stage = args.stage.resolve()
    if not (stage / ".3h-build-stage").is_file() or (stage / ".git").exists():
        parser.error("--stage must be a disposable purifier build stage")
    build = stage / "build"
    out = args.output.resolve()
    if out == build:
        parser.error("Choose a separate output directory for the diagnostic image")

    with ExitStack() as edits:
        def replace(name, before, after):
            source = stage / "main" / name
            original = source.read_text()
            if original.count(before) != 1:
                raise RuntimeError(f"Missing or ambiguous probe location in {name}")
            edits.callback(source.write_text, original)
            source.write_text(original.replace(before, after))

        hook = "void matter_binding_poll() {"
        probe = Path(__file__).with_name("exercise.h" if args.exercise else "probe.h").resolve()
        action = exercise_code() if args.exercise else "descriptor_probe::snapshot();"
        replace("matter_binding.cpp", hook, f'#include "{probe}"\n' + hook + """
  static bool captured;
  if (!captured && now_ms() >= 16000) {
    captured = true;
    """ + action + """
  }
""")
        if args.safe:
            replace("matter_autocurve.cpp", "!autocurve_store_load(&store, &state)", "true")
        if args.particles:
            flags = {"pm1": "PARTICLES_PM1", "pm10": "PARTICLES_PM10",
                     "both": "PARTICLES_PM1 | PARTICLES_PM10"}
            replace("matter_runtime.cpp", "particles = purifier_particles_load();",
                    f"particles = {flags[args.particles]};")

        subprocess.run(["ninja", "-C", str(build)], check=True)
        for file in ("airpurifier_matter.elf", "airpurifier_matter.bin", "ota_data_initial.bin",
                     "bootloader/bootloader.bin", "partition_table/partition-table.bin"):
            (out / file).parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(build / file, out / file)


if __name__ == "__main__":
    main()
