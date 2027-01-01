#!/usr/bin/env bash
# Called under the voice build lock. No global rustup toolchain or credentials.
set -euo pipefail
here=$(CDPATH='' cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
# shellcheck source=../../../scripts/lib/common.sh
source "$here/../../../scripts/lib/common.sh"
# shellcheck source=../../../scripts/lib/rust-paths.sh
source "$here/../../../scripts/lib/rust-paths.sh"

cache="$M5_REPO_ROOT/.local/esp-rust"
case "$(uname -sm)" in
  'Linux x86_64')
    host=x86_64-unknown-linux-gnu
    digest=$ESP_RUST_X86_64_SHA256
    ;;
  'Linux aarch64')
    host=aarch64-unknown-linux-gnu
    digest=$ESP_RUST_AARCH64_SHA256
    ;;
  *) die "ESP32-S3 の Rust ビルドには Linux x86_64 / aarch64 を使ってください。" ;;
esac
prefix="$cache/$ESP_RUST_VERSION-$host"
mkdir -p "$cache"

install_component() {
  local archive=$1 expected=$2
  shift 2
  if [[ ! -f $cache/$archive ]]; then
    curl --proto '=https' --proto-redir '=https' -fsSL --retry 3 --connect-timeout 20 --max-time 600 \
      "https://github.com/esp-rs/rust-build/releases/download/v$ESP_RUST_VERSION/$archive" -o "$staging/$archive"
    printf '%s  %s\n' "$expected" "$staging/$archive" | sha256sum --check --status -
    mv "$staging/$archive" "$cache/$archive"
  fi
  printf '%s  %s\n' "$expected" "$cache/$archive" | sha256sum --check --status - ||
    die "$archive の SHA-256 が一致しません。"
  tar -xJf "$cache/$archive" --strip-components=2 -C "$staging" "$@"
}

if [[ ! -d $prefix ]]; then
  staging=$(mktemp -d "$cache/install.XXXXXXXX")
  trap 'rm -rf -- "$staging"' EXIT
  install_component "rust-$ESP_RUST_VERSION-$host.tar.xz" "$digest" \
    "rust-nightly-$host/rustc" "rust-nightly-$host/cargo" "rust-nightly-$host/rust-std-$host"
  install_component "rust-src-$ESP_RUST_VERSION.tar.xz" "$ESP_RUST_SRC_SHA256" "rust-src-nightly/rust-src"
  mv "$staging" "$prefix"
  trap - EXIT
fi
export RUSTC="$prefix/bin/rustc" CARGO_HOME="$cache/cargo-home"
rust_path_flags "$cache" "$prefix"
if [[ $# == 0 ]]; then
  "$prefix/bin/cargo" build --manifest-path "$here/Cargo.toml" --target-dir "$M5_REPO_ROOT/.local/build/voice-rust" \
    --locked --release --target xtensa-esp32s3-none-elf -Z build-std=core
  exit 0
fi
[[ $# == 5 && $1 == --firmware ]] || die "Use stackchan/voice/build.sh"
umask 077
firmware="$here/../firmware"
gcc="$M5_REPO_ROOT/.local/arduino/data/packages/m5stack/tools/esp-x32/2601/bin"
[[ -x $gcc/xtensa-esp32s3-elf-gcc ]] || die "M5Stack CoreS3 ツールチェーンが見つかりません。task setup:stackchan を実行してください。"
export PATH="$prefix/bin:$gcc:$PATH" RUSTDOC="$prefix/bin/rustdoc" AKFW_CI="$5"
suffix=''
if [[ $AKFW_CI == true ]]; then suffix='-ci'; fi
work="$M5_REPO_ROOT/.local/build/akfw-sdk$suffix"
export AKFW_SDK_RS="$work/sdk.rs" AKFW_BMI_BIN="$work/bmi270.bin" AKFW_CONFIG_RS="$work/config.rs"
python3 "$firmware/build.py" bindings
python3 "$firmware/build.py" config "$2" "$3"
"$prefix/bin/cargo" build --manifest-path "$firmware/Cargo.toml" --target-dir "$M5_REPO_ROOT/.local/build/akfw$suffix" \
  --locked --release --target xtensa-esp32s3-none-elf -Z build-std=core,alloc
python3 "$firmware/build.py" link "$4"
