#!/usr/bin/env bash
set -euo pipefail

here=$(CDPATH='' cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
# shellcheck source=../../scripts/lib/common.sh
source "$here/../../scripts/lib/common.sh"
# shellcheck source=../../scripts/lib/rust-paths.sh
source "$here/../../scripts/lib/rust-paths.sh"
rust_path_flags "${RUSTUP_HOME:-$HOME/.rustup}"
# nix develop prepends an unused, checkout-specific RPATH. Keep the store
# search paths for libgcc and libc while dropping only that output directory.
if [[ -n ${out:-} && -n ${NIX_LDFLAGS:-} ]]; then
  export NIX_LDFLAGS="${NIX_LDFLAGS#"-rpath $out/lib "}"
fi
build="$M5_REPO_ROOT/.local/build/mcp"
cargo build --locked --release --manifest-path "$here/Cargo.toml" --target-dir "$build"
python3 - "$build/release/stackchan-mcp" "$M5_REPO_ROOT" << 'PY'
from pathlib import Path
import os
import sys

image = Path(sys.argv[1]).read_bytes()
for path in (Path(sys.argv[2]), Path.home()):
    if path != Path("/") and os.fsencode(path.resolve()) + b'/' in image:
        raise SystemExit("MCP release contains an absolute local path")
PY
