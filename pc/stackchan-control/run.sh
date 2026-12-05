#!/usr/bin/env bash
set -euo pipefail
SCRIPT_DIR=$(CDPATH='' cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
# Desktop/systemd launches do not inherit the interactive development shell.
if [[ ${STACKCHAN_ENV_LOADED:-0} != 1 ]] && { ! command -v arduino-cli > /dev/null || ! command -v mkdocs > /dev/null; }; then
  if command -v direnv > /dev/null; then
    export STACKCHAN_ENV_LOADED=1
    if [[ -x /nix/var/nix/profiles/default/bin/nix ]]; then
      export PATH="$PATH:/nix/var/nix/profiles/default/bin"
    fi
    exec direnv exec "$SCRIPT_DIR/../.." "$SCRIPT_DIR/run.sh" "$@"
  fi
fi
exec uv run --project "$SCRIPT_DIR" --frozen python "$SCRIPT_DIR/server.py" "$@"
