// ESP-IDF headers and macro initializers for the selected ESP32-S3 SDK.
// No application code. The SDK compiler supplies defaults with relocations
// (notably Wi-Fi OS and WPA callbacks) which bindgen cannot turn into constants.
#include <stdlib.h>
#include <stdio.h>
#include <errno.h>
#include <unistd.h>
#include <fcntl.h>
#include <time.h>
#include <sys/stat.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_heap_caps.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_psram.h"
#include "esp_private/esp_psram_extram.h"
#include "esp_private/startup_internal.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_rom_sys.h"
#include "nvs_flash.h"
#include "nvs.h"
#include "esp_littlefs.h"
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "driver/i2s_std.h"
#include "driver/i2s_pdm.h"
#include "driver/spi_master.h"
#include "driver/uart.h"
#include "driver/usb_serial_jtag.h"
#include "esp_wifi.h"
#include "esp_netif.h"
#include "esp_event.h"
#include "esp_sntp.h"
#include "esp_netif_sntp.h"
#include "mdns.h"
#include "esp_http_server.h"
#include "esp_http_client.h"
#include "esp_crt_bundle.h"
#include "esp_camera.h"
#include "img_converters.h"
#include "esp_wn_iface.h"
#include "esp_wn_models.h"
#include "model_path.h"
#include "esp_vfs_fat.h"
#include "driver/sdspi_host.h"
#include "sdmmc_cmd.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "host/ble_hs.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"
#include "mbedtls/platform.h"

// The SDK exports WPA as a runtime value. Rust copies it immediately before esp_wifi_init.
#define g_wifi_default_wpa_crypto_funcs {0}
const wifi_init_config_t SDK_WIFI = WIFI_INIT_CONFIG_DEFAULT();
#undef g_wifi_default_wpa_crypto_funcs
const httpd_config_t SDK_HTTPD = HTTPD_DEFAULT_CONFIG();
enum { SDK_CONSOLE_FLAGS = O_RDONLY, SDK_ASYNC_CONSOLE_FLAGS = O_RDONLY | O_NONBLOCK };
const i2s_chan_config_t SDK_I2S = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
const i2s_pdm_rx_clk_config_t SDK_PDM_CLOCK = I2S_PDM_RX_CLK_DEFAULT_CONFIG(16000);
const i2s_pdm_rx_slot_config_t SDK_PDM_SLOT =
    I2S_PDM_RX_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_MONO);
const i2s_std_clk_config_t SDK_I2S_CLOCK = I2S_STD_CLK_DEFAULT_CONFIG(16000);
const i2s_std_slot_config_t SDK_I2S_SLOT =
    I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO);
const sdmmc_host_t SDK_SD_HOST = SDSPI_HOST_DEFAULT();
const sdspi_device_config_t SDK_SD_DEVICE = SDSPI_DEVICE_CONFIG_DEFAULT();
const esp_sntp_config_t SDK_SNTP = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
