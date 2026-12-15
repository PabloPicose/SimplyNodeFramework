#!/usr/bin/env bash
# Runs clang-tidy (checks in .clang-tidy) on the library lines changed since <base>.
# Usage: .github/scripts/check-tidy.sh <base-commit> <build-dir with compile_commands.json>
set -euo pipefail
base=${1:?usage: check-tidy.sh <base-commit> <build-dir>}
build=${2:?usage: check-tidy.sh <base-commit> <build-dir>}
tidy_diff=$(command -v clang-tidy-diff.py || ls /usr/bin/clang-tidy-diff*.py | tail -n 1)

# Tests are left out (gtest macros are noisy) and Emscripten sources have no native compile command.
git diff -U0 "$base" -- 'lib/*.cpp' ':(exclude)lib/*/test/*' ':(exclude)*Emscripten*' ':(exclude)*EpollPollerStub*' |
    python3 "$tidy_diff" -p1 -path "$build" -quiet
