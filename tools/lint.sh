#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
rg --files main components products | rg '\.(c|cpp|h)$' | while IFS= read -r file; do
  clang-format --dry-run --Werror "$file"
done
