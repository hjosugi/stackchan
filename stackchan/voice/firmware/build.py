"""Build an AKFW Rust application against the pinned ESP-IDF supplied with CoreS3."""
from pathlib import Path
import hashlib
import json
import os
import re
import subprocess
import sys

HERE = Path(__file__).resolve().parent
VOICE = HERE.parent
ROOT = VOICE.parents[1]
LOCAL = ROOT / ".local"
PACKAGES = LOCAL / "arduino/data/packages/m5stack"
VERSION = dict(line.split("=", 1) for line in (ROOT / "versions.env").read_text().splitlines()
               if "=" in line and not line.startswith("#"))["M5_CORE_VERSION"]
SDK = PACKAGES / f"tools/esp32s3-libs/{VERSION}"
MEMORY = SDK / "qio_qspi"
SUFFIX = "-ci" if os.getenv("AKFW_CI") == "true" else ""
WORK = LOCAL / f"build/akfw-sdk{SUFFIX}"
GCC = "xtensa-esp32s3-elf-gcc"


def run(*args, **kwargs):
    subprocess.run(args, check=True, **kwargs)


def flags(name):
    return "@" + str(SDK / "flags" / name)


def config(header, mask):
    """Translate the validated build settings without printing values to compiler logs."""
    files = WORK / "config"
    files.mkdir(exist_ok=True)
    lines = [f"pub const PLUGINS: u16 = {int(mask)};"]
    for line in Path(header).read_text().splitlines():
        field = re.fullmatch(r"#define SCV_([A-Z_0-9]+) (.+)", line)
        if not field:
            continue
        name, raw = field.groups()
        if raw.startswith('"'):
            try:
                val = json.loads(raw, strict=False)
            except ValueError:
                raise SystemExit(f"Invalid string {name}") from None
            if "\0" in val or "\r" in val or "\n" in val:
                raise SystemExit(f"Invalid characters in {name}")
            if name in ("WIFI_SSID", "WIFI_PASSWORD") and len(val.encode()) > (32 if name == "WIFI_SSID" else 64):
                raise SystemExit(f"Invalid length for {name}")
            path = files / name
            path.write_text(val)
            lines.append(f'pub const {name}: &str = include_str!("config/{name}");')
        elif name == "MONTHLY_BUDGET_USD":
            if not re.fullmatch(r"[0-9]+(?:\.[0-9]+)?f?", raw):
                raise SystemExit("Invalid dollar limit")
            lines.append(f"pub const {name}: f64 = {float(raw.removesuffix('f'))!r};")
        elif raw in {"true", "false"}:
            lines.append(f"pub const {name}: bool = {raw};")
        elif raw.isdecimal():
            ty = "u16" if name.endswith("_PORT") else "u32"
            lines.append(f"pub const {name}: {ty} = {int(raw)};")
        else:
            raise SystemExit(f"Invalid build value for {name}")
    (WORK / "config.rs").write_text("\n".join(lines) + "\n")


def bindings():
    # The chip's own initialization image, supplied with the pinned M5Unified.
    imu = LOCAL / "arduino/user/libraries/M5Unified/src/utility/imu/BMI270_config.inl"
    data = bytes(int(v, 16) for v in re.findall(r"0x[0-9a-fA-F]{2}", imu.read_text()))
    if hashlib.sha256(data).hexdigest() != "2d75e68e343a13ff99be98261dfbd99d9e8c6f267da9e3c5aeb883276ad178db":
        raise SystemExit("Unexpected BMI270 configuration in M5Unified")
    (WORK / "bmi270.bin").write_bytes(data)
    # GCC preprocesses all headers for the actual chip, including newlib. Clang
    # only sees this single translation unit. Verify sizes with the *target*
    # compiler to catch a packing/SDK mismatch before any firmware is linked.
    source = HERE / "sdk.h"
    unit = WORK / "idf.i"
    common = [GCC, "-x", "c", flags("c_flags"), flags("defines"), "-I", MEMORY / "include",
              "-iprefix", str(SDK / "include") + "/", flags("includes")]
    run(*common, "-E", "-P", source, "-o", unit)
    # Only GCC compiles inline assembly. Generic Clang uses r for Xtensa address registers.
    unit.write_text(re.sub(r'"(=?)a" (?=\(__tmp\))', r'"\1r" ', unit.read_text()))
    run(*common, "-Os", "-c", source, "-o", WORK / "defaults.o")
    functions = ("esp_(heap_caps|psram|timer|random|log|restart|rom|netif|event|wifi|http_client|crt_bundle|"
                 "camera|srmodel|wn|vfs|littlefs|register_littlefs|unregister_littlefs).*|"
                 "(heap_caps|nvs|i2s|i2c|spi|uart|gpio|httpd|mdns|sntp|nimble|ble|sdspi|sdmmc|"
                 "mbedtls_platform|os_mbuf)_.*|usb_serial_jtag_is_driver_installed|"
                 "(xTask|uxTask|vTask|vQueue|xQueue).*|abort|free|time|setenv|tzset|localtime_r|gmtime_r|"
                 "__errno|open|read|ferror|fopen|fclose|fread|fwrite|fseek|fflush|fsync|fileno|rename|remove|ftell|mkdir|"
                 "frame2jpg|fmt2jpg|printf|puts")
    variables = ("SDK_.*|WIFI_.*|IP_EVENT.*|ESP_.*|BLE_.*|I2S_.*|GPIO_.*|SPI_.*|UART_.*|"
                 "NVS_.*|MALLOC_CAP_.*|HTTP.*|CONFIG_FREERTOS_HZ|ble_hs_cfg|portMAX_DELAY|g_wifi_default_wpa_crypto_funcs")
    types = ("esp_system_init_fn_t|ble_.*|httpd_.*|esp_wn_iface_t|wifi_.*|ip_event_got_ip_t|"
             "esp_sntp_config_t|gpio_num_t|esp_littlefs_config_t|esp_netif_ip_info_t")
    run("bindgen", unit, "--use-core", "--no-layout-tests", "--no-doc-comments",
        "--no-derive-debug", "--no-prepend-enum-name", "--rust-edition", "2021",
        "--allowlist-function", functions, "--allowlist-var", variables, "--allowlist-type", types,
        "--output", WORK / "sdk.rs", "--", "-x", "c", "--target=riscv32-none-elf",
        "-ffreestanding", "-funsigned-char", "-Wno-everything")
    layout(common)


def layout(common):
    types = """esp_system_init_fn_t wifi_init_config_t wifi_config_t wifi_sta_config_t
    httpd_config_t httpd_req_t httpd_uri_t esp_http_client_config_t esp_http_client_event_t
    esp_sntp_config_t uart_config_t i2c_device_config_t i2c_master_bus_config_t
    spi_bus_config_t spi_device_interface_config_t spi_transaction_t
    i2s_chan_config_t i2s_pdm_rx_config_t i2s_std_config_t camera_config_t camera_fb_t
    esp_wn_iface_t esp_vfs_littlefs_conf_t sdmmc_host_t sdspi_device_config_t
    struct:ble_hs_cfg struct:ble_gatt_svc_def struct:ble_gatt_chr_def struct:ble_gatt_access_ctxt
    struct:ble_gap_event struct:ble_gap_adv_params struct:ble_hs_adv_fields struct:os_mbuf""".split()
    fields = ["httpd_req_t.content_len", "httpd_req_t.uri", "httpd_uri_t.handler",
              "wifi_init_config_t.wpa_crypto_funcs", "camera_config_t.sccb_i2c_port",
              "struct:ble_hs_cfg.sync_cb", "struct:ble_gatt_access_ctxt.om",
              "esp_http_client_config_t.crt_bundle_attach", "spi_transaction_t.length",
              "esp_wn_iface_t.detect", "i2s_std_config_t.gpio_cfg"]
    declarations = ['#include "sdk.h"']
    checks = []
    for item in types + fields:
        ty, _, field = item.partition(".")
        rust_type = ty.split(":")[-1]
        c_type = ty.replace(":", " ")
        expressions = [
            (f"sizeof({c_type})", f"size_of::<{rust_type}>()"),
            (f"_Alignof({c_type})", f"align_of::<{rust_type}>()"),
        ] if not field else [
            (f"__builtin_offsetof({c_type}, {field})", f"offset_of!({rust_type}, {field})")
        ]
        for c, rust in expressions:
            declarations.append(f"char abi_{len(checks)}[1+{c}];")
            checks.append(rust)
    probe = WORK / "layout.o"
    run(*common, "-I", HERE, "-c", "-", "-o", probe, input="\n".join(declarations), text=True)
    symbols = subprocess.check_output(["xtensa-esp32s3-elf-nm", "-S", probe], text=True)
    sizes = {int(n): int(size, 16) - 1 for size, n in re.findall(r"\w+ (\w+) \w abi_(\d+)", symbols)}
    with (WORK / "sdk.rs").open("a") as out:
        out.write("\nconst _: () = {\nuse core::mem::{size_of, align_of, offset_of};\n")
        for n, expr in enumerate(checks):
            out.write(f"assert!({expr} == {sizes[n]});\n")
        out.write("};\n")


def link(build):
    build.mkdir(parents=True, exist_ok=True)
    binary = build / "StackchanVoice.ino"
    # No Arduino setup/loop or Arduino wrappers. Preserve IDF startup hooks.
    ld_flags = (SDK / "flags/ld_flags").read_text()
    for flag in ["-u _Z5setupv", "-u _Z4loopv", "-Wl,--wrap=log_printf"]:
        ld_flags = ld_flags.replace(flag, "")
    library = LOCAL / f"build/akfw{SUFFIX}/xtensa-esp32s3-none-elf/release/libakfw.a"
    run(GCC, f"-Wl,--Map={binary}.map", f"-L{SDK}/lib", f"-L{SDK}/ld", f"-L{MEMORY}",
        "-Wl,--wrap=bt_osi_mem_malloc,--wrap=bt_osi_mem_calloc",
        "-Wl,--wrap=xTaskCreatePinnedToCore",
        *ld_flags.split(), "-Wl,-z,noexecstack", "-u", "AKFW_PSRAM", flags("ld_scripts"), "-Wl,--start-group",
        library, WORK / "defaults.o", flags("ld_libs"), "-Wl,--end-group", "-Wl,-EL", "-o", f"{binary}.elf")
    image = ["esptool", "--chip", "esp32s3", "elf2image", "--flash-mode", "dio",
             "--flash-freq", "80m", "--flash-size", "16MB"]
    run(*image, "--elf-sha256-offset", "0xb0", "-o", f"{binary}.bin", f"{binary}.elf")
    run(*image, "-o", f"{binary}.bootloader.bin", SDK / "bin/bootloader_qio_80m.elf")
    run(sys.executable, PACKAGES / f"hardware/esp32/{VERSION}/tools/gen_esp32part.py", "-q",
        VOICE / "StackchanVoice/partitions.csv", f"{binary}.partitions.bin")
    app = Path(f"{binary}.bin").read_bytes()
    for path in (ROOT, (LOCAL / "esp-rust").resolve(), Path.home().resolve()):
        if path != Path("/") and os.fsencode(path) + b"/" in app:
            raise SystemExit("Rust firmware contains an absolute local path")
    length = len(app)
    if length > 0x300000:
        raise SystemExit("Rust application exceeds the K151 app partition")
    print(f"AKFW Rust app {length} / {0x300000} bytes")


if __name__ == "__main__":
    os.umask(0o077)
    WORK.mkdir(parents=True, exist_ok=True)
    if sys.argv[1:2] == ["link"]:
        link(Path(sys.argv[2]) if len(sys.argv) == 3 else WORK)
    elif sys.argv[1:2] == ["config"] and len(sys.argv) == 4:
        config(sys.argv[2], sys.argv[3])
    elif sys.argv[1:] in ([], ["bindings"]):
        bindings()
    else:
        raise SystemExit("build.py [bindings | config HEADER MASK | link OUTPUT]")
