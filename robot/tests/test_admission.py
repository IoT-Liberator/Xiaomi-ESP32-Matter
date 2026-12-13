"""Run the RVC Matter command callbacks against a controllable queue admission."""

import os
from pathlib import Path
import subprocess
import tempfile


def callbacks():
    source = (Path(__file__).resolve().parents[1] / "main/matter_rvc.cpp").read_text()
    clean = source.index("class CleanModes")
    start = source.index("  void HandleChangeToMode(", clean)
    end = source.index("  ModeBase::Instance *instance()", start)
    # A stand-in for the SDK base class has no virtual dispatch.
    mode = source[start:end].replace(" override {", " {")
    start = source.index("  static void answer(", end)
    end = source.index("} op_states;", start)
    return mode + source[start:end]


TYPES = r"""
#include "rvc_model.h"
#include <cassert>
#include <cstdio>
namespace chip {
struct CharSpan { static const char *fromCharString(const char *text) { return text; } };
}
namespace ModeBase::Commands::ChangeToModeResponse {
struct Type {
  struct { void SetValue(const char *) {} } statusText;
  uint8_t status = 0xff;
};
}
namespace OperationalState {
struct GenericOperationalError {
  uint8_t value = 0xff;
  void Set(uint8_t v) { value = v; }
};
}
struct { rvc_view_t view{}; } shared;
static rvc_plan_t next_plan{};
extern "C" rvc_plan_t rvc_plan_clean_mode(const rvc_view_t *, uint8_t) { return next_plan; }
bool available;
unsigned submitted;
bool send(const rvc_plan_t &) { ++submitted; return available; }
"""
TEST = r"""
int main() {
  ModeBase::Commands::ChangeToModeResponse::Type mode;
  OperationalState::GenericOperationalError op;
  HandleChangeToMode(1, mode);
  answer(next_plan, op);
  assert(mode.status == RVC_MODE_GENERIC_FAILURE && op.value == RVC_ERR_UNABLE_TO_COMPLETE);
  available = true;
  HandleChangeToMode(1, mode);
  answer(next_plan, op);
  assert(mode.status == RVC_MODE_SUCCESS && op.value == RVC_ERR_NONE);
  next_plan.mode_status = RVC_MODE_CLEANING_IN_PROGRESS;
  next_plan.op_error = RVC_ERR_COMMAND_INVALID_IN_STATE;
  HandleChangeToMode(1, mode);
  answer(next_plan, op);
  assert(mode.status == next_plan.mode_status && op.value == next_plan.op_error);
  assert(submitted == 4);
  puts("PASS CleanMode and operational responses distinguish refused queue, accepted and invalid state");
}
"""


def main():
    with tempfile.TemporaryDirectory() as work:
        exe = Path(work) / "admission"
        subprocess.run(
            [
                os.environ.get("CXX", "c++"),
                "-std=c++17",
                "-Wall",
                "-Wextra",
                "-Werror",
                "-fsanitize=address,undefined",
                "-fno-sanitize-recover=all",
                "-I",
                Path(__file__).resolve().parents[1] / "main",
                "-x",
                "c++",
                "-",
                "-o",
                exe,
            ],
            input=TYPES + callbacks() + TEST,
            text=True,
            check=True,
        )
        subprocess.run([exe], check=True)


if __name__ == "__main__":
    main()
