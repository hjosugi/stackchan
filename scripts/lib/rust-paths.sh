#!/usr/bin/env bash

# Panic locations are retained even after stripping the release executable.
# Cargo canonicalizes shared caches when it builds core and alloc. Map both
# the checkout spelling and the resolved cache, preserving existing flags.
rust_path_flags() {
  local path
  local -a flags=()
  if [[ -n ${CARGO_ENCODED_RUSTFLAGS:-} ]]; then
    flags+=("$CARGO_ENCODED_RUSTFLAGS")
  elif [[ ! -v CARGO_ENCODED_RUSTFLAGS && -n ${RUSTFLAGS:-} ]]; then
    read -ra flags <<< "$RUSTFLAGS"
  fi
  for path in "$HOME" "${CARGO_HOME:-$HOME/.cargo}" "$@"; do
    [[ -d $path && $path != / ]] || continue
    flags+=("--remap-path-prefix=$(realpath -- "$path")=.")
  done
  flags+=("--remap-path-prefix=$M5_REPO_ROOT=.")
  local IFS=$'\x1f'
  export CARGO_ENCODED_RUSTFLAGS="${flags[*]}"
}
