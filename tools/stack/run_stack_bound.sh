#!/usr/bin/env bash
# The static stack bound of one firmware image: ELF, objdump, nm, table. See BUILD.bazel.
set -euo pipefail
here="$(dirname "$(readlink -f "${BASH_SOURCE[0]}")")"
exec python3 "$here/stack_bound.py" --elf "$1" --objdump "$2" --nm "$3" --table "$4" --report
