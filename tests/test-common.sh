#!/usr/bin/env bash
set -euo pipefail
# shellcheck disable=SC2034

TEST_ROOT=$(mktemp -d)
trap 'rm -rf -- "$TEST_ROOT"' EXIT

REPO_ROOT=$(CDPATH='' cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
export M5_SYSFS_ROOT="$TEST_ROOT/sys"
export M5_DEV_ROOT="$TEST_ROOT/dev"
export M5_BY_ID_ROOT="$TEST_ROOT/dev/serial/by-id"
export M5_ENV_FILE="$TEST_ROOT/.env"

mkdir -p "$M5_SYSFS_ROOT/1-1" "$M5_SYSFS_ROOT/1-1:1.0/tty/ttyACM0" "$M5_BY_ID_ROOT"
printf '303a\n' > "$M5_SYSFS_ROOT/1-1/idVendor"
printf '1001\n' > "$M5_SYSFS_ROOT/1-1/idProduct"
printf 'Espressif\n' > "$M5_SYSFS_ROOT/1-1/manufacturer"
printf 'USB JTAG/serial debug unit\n' > "$M5_SYSFS_ROOT/1-1/product"
printf 'test-serial\n' > "$M5_SYSFS_ROOT/1-1/serial"
: > "$M5_DEV_ROOT/ttyACM0"
ln -s ../../ttyACM0 "$M5_BY_ID_ROOT/usb-test-if00"

# shellcheck source=../scripts/lib/common.sh
source "$REPO_ROOT/scripts/lib/common.sh"

detect_m5_usb
[[ $DETECTED_VID == 303a ]]
[[ $DETECTED_PID == 1001 ]]
[[ $DETECTED_SERIAL == test-serial ]]
[[ $DETECTED_PORT == "$M5_BY_ID_ROOT/usb-test-if00" ]]

M5_MODEL=M5StackChan
M5_FQBN=m5stack:esp32:m5stack_cores3
M5_PORT=$DETECTED_PORT
M5_USB_SERIAL=$DETECTED_SERIAL
M5_USB_VID=$DETECTED_VID
M5_USB_PID=$DETECTED_PID
printf 'OPENAI_API_KEY=test-only\n' > "$M5_ENV_FILE"
write_local_env
[[ $(env_get OPENAI_API_KEY "$M5_ENV_FILE") == test-only ]]

unset M5_MODEL M5_FQBN M5_PORT M5_USB_SERIAL M5_USB_VID M5_USB_PID
load_local_env
[[ $M5_MODEL == M5StackChan ]]
[[ $M5_USB_SERIAL == test-serial ]]
[[ $(stat -c %a "$M5_ENV_FILE") == 600 ]]

verify_bound_device
acl=/run/current-system/sw/bin/setfacl
rule=$(bound_serial_rule 1000 "$acl")
[[ $rule == *'ACTION=="add|change"'* && $rule == *'SUBSYSTEM=="tty"'* ]]
[[ $rule == *'ATTRS{idVendor}=="303a", ATTRS{idProduct}=="1001", ATTRS{serial}=="test-serial"'* ]]
[[ $rule == *'RUN+="/run/current-system/sw/bin/setfacl -m u:1000:rw -- /dev/%k"' ]]
[[ $rule != *GROUP* && $rule != *MODE* && $rule != *OWNER* && $rule != *uaccess* ]]
for invalid in '' '*' '?' '[ab]' 'a|b' 's%"' $'one\ntwo' 'a b' 'id,other'; do
  if (DETECTED_SERIAL=$invalid bound_serial_rule 1000 "$acl") > /dev/null 2>&1; then
    die "USBシリアルのパターン文字を拒否できませんでした。"
  fi
done
if (bound_serial_rule 0 "$acl") > /dev/null 2>&1 || (bound_serial_rule 1000 /tmp/setfacl) > /dev/null 2>&1; then
  die "無効な権限設定を拒否できませんでした。"
fi
[[ -x $REPO_ROOT/scripts/install-udev-rule.sh ]]
"$REPO_ROOT/scripts/install-udev-rule.sh" > /dev/null

(
  # shellcheck source=../scripts/lib/rust-paths.sh
  source "$REPO_ROOT/scripts/lib/rust-paths.sh"
  shared="$TEST_ROOT/shared toolchain"
  mkdir -p "$shared"
  ln -s "$shared" "$TEST_ROOT/tools"
  export CARGO_ENCODED_RUSTFLAGS=$'-C\x1fopt-level=1'
  rust_path_flags "$TEST_ROOT/tools"
  [[ $CARGO_ENCODED_RUSTFLAGS == $'-C\x1fopt-level=1\x1f'* ]]
  [[ $CARGO_ENCODED_RUSTFLAGS == *$'\x1f'"--remap-path-prefix=$(realpath "$shared")=."$'\x1f'* ]]
)

redacted_output=$(printf '%s\n' \
  'Chip type: ESP32-S3' \
  'Serial port /dev/serial/by-id/usb-device-private-id-if00:' \
  'Connected to ESP32-S3 on /dev/serial/by-id/usb-device-private-id-if00:' \
  'MAC: 00:11:22:33:44:55' \
  'Base MAC: 00:11:22:33:44:55' \
  'SerialNumber: private-device-id' \
  'Detected flash size: 16MB' |
  redact_device_identity)
[[ $redacted_output == *'Chip type: ESP32-S3'* ]]
[[ $redacted_output == *'Detected flash size: 16MB'* ]]
[[ $redacted_output != *'00:11:22:33:44:55'* ]]
[[ $redacted_output != *'private-device-id'* ]]
[[ $redacted_output == *'/dev/serial/by-id/[redacted]'* ]]

printf 'M5_UNSUPPORTED=value\n' >> "$M5_ENV_FILE"
if (load_local_env) > /dev/null 2>&1; then
  printf '未対応の.envキーを拒否できませんでした。\n' >&2
  exit 1
fi

printf 'common.sh tests: OK\n'
