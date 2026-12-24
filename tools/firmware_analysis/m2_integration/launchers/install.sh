#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "$0")" && pwd)"
if ! command -v python3 >/dev/null 2>&1; then
    echo "Python 3.8+ is required. Please install python3 first." >&2
    exit 1
fi
exec python3 -B "$ROOT/tools/firmware_analysis/m2_integration/oneclick_installer.py" "$@"
