#!/usr/bin/env bash
# Fails if the C++ lines changed since <base> do not follow .clang-format.
# Usage: .github/scripts/check-format.sh <base-commit>
set -euo pipefail
base=${1:?usage: check-format.sh <base-commit>}

diff=$(git clang-format --diff "$base" --extensions cpp,h) || true
case "$diff" in
    "" | "no modified files to format" | *"did not modify any files"*)
        echo "Format OK"
        ;;
    *)
        echo "$diff"
        echo "Run: git clang-format $base" >&2
        exit 1
        ;;
esac
