#include "board/board.hpp"

#include "bc250/config.hpp"
#include "hardware/gpio.h"
#include "hardware/structs/ioqspi.h"
#include "hardware/structs/sio.h"
#include "hardware/sync.h"
#include "pico/cyw43_arch.h"
#include "pico/time.h"

namespace board {

bool init() {
    gpio_init(config::kPowerPulsePin);
    gpio_put(config::kPowerPulsePin, false);
    gpio_set_dir(config::kPowerPulsePin, GPIO_OUT);

    // Pulled down so an unwired sense pin reads "BC250 off".
    gpio_init(config::kPowerSensePin);
    gpio_set_dir(config::kPowerSensePin, GPIO_IN);
    gpio_pull_down(config::kPowerSensePin);

    return cyw43_arch_init() == 0;
}

// Same technique as pico-examples picoboard/bootsel_button: the button pulls
// the flash chip-select low, so release the output and read the pad. Runs from
// RAM because XIP is unusable while CS is floating.
bool __no_inline_not_in_flash_func(bootsel_pressed)() {
    constexpr uint kCsPinIndex = 1;
    constexpr uint32_t kCsInBit = 1u << 1;  // QSPI_SS in GPIO_HI_IN (RP2040 and RP2350)
    const uint32_t flags = save_and_disable_interrupts();

    hw_write_masked(&ioqspi_hw->io[kCsPinIndex].ctrl,
                    GPIO_OVERRIDE_LOW << IO_QSPI_GPIO_QSPI_SS_CTRL_OEOVER_LSB,
                    IO_QSPI_GPIO_QSPI_SS_CTRL_OEOVER_BITS);
    // Let the pad settle; about 10 us at 125 MHz.
    for (int i = 0; i < 1000; ++i) {
        __asm volatile("nop");
    }
    const bool pressed = (sio_hw->gpio_hi_in & kCsInBit) == 0;
    hw_write_masked(&ioqspi_hw->io[kCsPinIndex].ctrl,
                    GPIO_OVERRIDE_NORMAL << IO_QSPI_GPIO_QSPI_SS_CTRL_OEOVER_LSB,
                    IO_QSPI_GPIO_QSPI_SS_CTRL_OEOVER_BITS);

    restore_interrupts(flags);
    return pressed;
}

void led(bool on) { cyw43_arch_gpio_put(CYW43_WL_GPIO_LED_PIN, on); }

uint32_t now_ms() { return to_ms_since_boot(get_absolute_time()); }

void power_pulse_set(bool on) { gpio_put(config::kPowerPulsePin, on); }

bool power_sense_raw() { return gpio_get(config::kPowerSensePin); }

}  // namespace board
