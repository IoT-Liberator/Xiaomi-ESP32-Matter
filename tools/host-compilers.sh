# Shared by all host runners after parsing --coverage.
if (( coverage )); then
  export CC=${CC:-clang}
  export CXX=${CXX:-clang++}
  for compiler in "$CC" "$CXX"; do
    if ! "$compiler" --version | head -n 1 | grep -qi clang; then
      echo "Coverage requires Clang for both CC and CXX (found $compiler)" >&2
      exit 2
    fi
  done
fi
