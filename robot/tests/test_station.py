"""Build the actual J1 parser and station hooks against in-memory doubles."""
import os
from pathlib import Path
import subprocess
import tempfile

def main():
    here = Path(__file__).resolve().parent
    root = here.parents[1]
    src = (here.parent / "main/matter_rvc.cpp").read_text()
    ops = src[src.index("constexpr char kStationKey"):src.index("void bench_event(")]
    ops += src[src.index('extern "C" CHIP_ERROR threeh_wifi_prepare_complete('):
               src.index('extern "C" bool matter_rvc_start(void)')]
    unit = '#include "station_fakes.h"\n' + ops + '\n#include "station_tests.inc"\n'
    with tempfile.TemporaryDirectory() as tmp:
        exe = Path(tmp) / "station"
        env = dict(os.environ, TMPDIR=tmp)
        subprocess.run([os.environ.get("CXX", "c++"), "-std=c++17", "-Wall", "-Wextra", "-Werror",
                        "-fsanitize=address,undefined", "-fno-sanitize-recover=all",
                        "-I", here, "-I", root/"main", "-I", here.parent/"main",
                        root/"main/wifi_broker.cpp", "-x", "c++", "-", "-lz", "-o", exe],
                       input=unit, text=True, env=env, check=True)
        subprocess.run([exe], check=True, env=env)

if __name__ == "__main__":
    main()
