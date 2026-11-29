// Bluepad32 5.0.0-beta1 reads its build options from this header on non-ESP-IDF
// targets. Values follow third_party/bluepad32/examples/pico_w/src/sdkconfig.h.
#pragma once

#define CONFIG_BLUEPAD32_MAX_DEVICES 4
#define CONFIG_BLUEPAD32_MAX_ALLOWLIST 4
#define CONFIG_BLUEPAD32_GAP_SECURITY 1
#define CONFIG_BLUEPAD32_ENABLE_BLE_BY_DEFAULT 1

#define CONFIG_BLUEPAD32_PLATFORM_CUSTOM
#define CONFIG_TARGET_PICO_W

// 1 == errors, 2 == info. Release stdio is a blocking UART write, and
// Bluepad32 logs several lines per rejected advert from the one context that
// also runs USB and the supervisor, so release keeps errors only.
#if BC250_DEV_LOG
#define CONFIG_BLUEPAD32_LOG_LEVEL 2
#else
#define CONFIG_BLUEPAD32_LOG_LEVEL 1
#endif
