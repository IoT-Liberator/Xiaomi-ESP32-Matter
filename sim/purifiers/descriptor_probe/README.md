# Inspect the running purifier data model

This diagnostic reads Matter attributes locally on the CHIP task in esp-emu.
The [probe](probe.h) reads each visible endpoint through the data model
provider. CHIP encodes the reports and supplies the global lists from
metadata. The [runner](run.py) decodes both the paths and the values with
the pinned SDK's TLV reader. These tests cover the local model before
commissioning. Fabric access, subscriptions and controller presentation
need their own tests.

## Expected layout

The [Operating Profiles contract](../../../docs/OPERATING_PROFILES.md)
lives at EP1 / 0xFFF2FC01 on a normal boot. The
[9004 Operating Profiles fixture](../../../tests/fixtures/purifier_endpoints_9004.json)
lists the four endpoints and the vendor attributes for this build.
Only a normal boot supplies the profile server. It must expose
all 11 profile attributes, five accepted commands, no generated commands,
revision 1 and FeatureMap 0x1F.

The verifier expects fresh-flash defaults. It checks every catalog entry,
the three assignments and masks, the context and selected profile, the
confirmation state, pending flag and error, particle response, empty rules
and startup policies. A confirmed active profile may differ from the
selected one.

## Prepare the images

From the repository root, follow the [build guide](../../../docs/BUILDING.md)
with temporary development keys and the pinned SDK. Set `MATTER_BUILD_STAGE`
to a disposable stage outside the checkout with no spaces in its path.
Use a separate directory for the normal build output. In Bash, with the
SDK environment active, run the following.

```bash
export MATTER_BUILD_OUT="$PWD/build/descriptor-base"
tools/build-firmware.sh
out="$PWD/build/descriptor-probe"
probe=sim/purifiers/descriptor_probe/build.py
python3 -B "$probe" --stage "$MATTER_BUILD_STAGE" --output "$out/normal"
python3 -B "$probe" --stage "$MATTER_BUILD_STAGE" --output "$out/safe" --safe
for path in pm1 pm10; do
    python3 -B "$probe" --stage "$MATTER_BUILD_STAGE" --output "$out/$path" --particles "$path"
done
```

[The build helper](build.py) restores the stage's source files after each
build. The stage's compiled artifacts still contain the last probe. Use
only the separate diagnostic copies in the simulator. Keep the original
build output for size measurements. Never install a diagnostic image.

## Run and compare

Prepare [the cooperative images](../../cooperative/README.md) with their
own MCU revision. For this step use the [CortexSim environment](../../cortexsim/README.md)
and [esp-emu dependencies](../../e2e/README.md#real-esp32-firmware-with-an-external-mcu).
Set `MCU_ROOT` back to the original MCU pin for the 3H bootloader stand-ins.
Keep `ESP_MATTER_PATH` set for TLV decoding. In the simulator Python
environment run the following from the repository root.

```bash
source sim/cortexsim/common.sh
build_simulator
(cd "$MCU_ROOT/sim/standin" && cargo build --release --locked)
export E2E_STANDIN_DIR="$MCU_ROOT/sim/standin/target/thumbv7em-none-eabihf/release"
out="$PWD/build/descriptor-probe"
check=(python3 -B sim/purifiers/check_descriptors.py --layout profiles --version 0.9.4/9004)

capture_descriptors() {
    local variant=$1 board=$2
    shift 2
    E2E_ESP_BUILD="$out/$variant" python3 -B -m sim.purifiers.descriptor_probe.run \
        --profile "$board" "$@" > "$out/$variant-$board.log"
}

for board in mb3 meb1 mb5 vb4 za1; do
    capture_descriptors normal "$board"
    "${check[@]}" --profile "$board" "$out/normal-$board.log"
    capture_descriptors safe "$board"
    "${check[@]}" --profile "$board" --safe "$out/safe-$board.log"
done
for path in pm1 pm10; do
    capture_descriptors "$path" mb3
    "${check[@]}" --profile mb3 --particles "$path" "$out/$path-mb3.log"
done
E2E_ESP_BUILD="$out/normal" python3 -B -m sim.purifiers.descriptor_probe.run \
    --profile vb4 --h44 > "$out/h44-vb4.log"
"${check[@]}" --profile vb4 --particles both "$out/h44-vb4.log"
```

The normal probe leaves endpoint creation unchanged. The H44 run feeds
synthetic frames to the 4 Pro's sensor UART. It captures fresh flash and
the automatic restart that registers PM1 and PM10. The single-particle
variants override the remembered capabilities at startup. They exercise
the two possible layouts independently of sensor discovery.

The safe variant simulates a failed AutoCurve store load. It exercises the
normal fallback path without damaging NVS.
Each log includes a synthetic profile, version, endpoint descriptors,
measurement values and units, mode descriptions and vendor metadata.
It omits raw device logs, pairing material and identifiers.

## Run the 3H setup commands

Build an additional simulator-only image with the same disposable stage
and active SDK as above. Regenerate it when the
[setup vectors](../../../tests/fixtures/operating_profiles_commands.tsv)
change. Run the second command in the same simulator environment as the
descriptor reader.

```bash
python3 -B sim/purifiers/descriptor_probe/build.py --stage "$MATTER_BUILD_STAGE" \
    --output "$PWD/build/descriptor-probe/exercise" --exercise
E2E_ESP_BUILD="$PWD/build/descriptor-probe/exercise" \
    python3 -B -m sim.purifiers.descriptor_probe.exercise
```

The [probe](exercise.h) invokes all five commands through the running CHIP
provider. The [runner](exercise.py) checks status and reads the persisted
preferences and selected profile after each Invoke, including rejected
requests. It repeats a rule and both context flags before restarting the
simulated ESP32 with the same flash. The first read after restart must
show the restored settings, Night retained and Away cleared by startup
policy. The runner also checks Manage metadata and group rejection.
Direct calls use synthetic subjects and bypass network ACL enforcement.
The test does not establish a CASE session or confirm a physical response.

## Historical captures

The experimental selector image and the current Operating Profiles image
both report 0.9.4/9004. The verifier checks the version on every snapshot.
Select the expected layout independently with `--layout profiles` (default)
or `--layout selectors` for the
[archived selector fixture](../../../tests/fixtures/purifier_endpoints_9004_selectors.json).
Use `--include-internal` only for archived selector diagnostics.

```bash
python3 -B sim/purifiers/check_descriptors.py --profile mb3 --layout selectors "$archive/mb3.log"
python3 -B sim/purifiers/check_descriptors.py --profile mb3 --layout selectors \
    --include-internal "$archive/mb3-internal.log"
```

On a normal boot, inspect the EP1 server list and root PartsList to
distinguish the two layouts. In safe mode they expose identical descriptors.
A safe-mode capture alone cannot identify the original layout.
