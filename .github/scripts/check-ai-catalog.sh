#!/usr/bin/env bash
# Fails if a public header is not listed in docs/AI.md.
# Usage: .github/scripts/check-ai-catalog.sh
set -euo pipefail
cd "$(dirname "$0")/../.."

missing=0
for header in lib/*/src/SNF*/*.h lib/Profiler/include/Profiler/*.h; do
    include="$(basename "$(dirname "$header")")/$(basename "$header")"
    if ! grep -qF "<$include>" docs/AI.md; then
        echo "Missing in docs/AI.md: <$include>" >&2
        missing=1
    fi
done
[ "$missing" -eq 0 ] && echo "Catalog OK"
exit "$missing"
