#include "battery.h"
#include "pico/stdlib.h"
#include "hardware/adc.h"
#include "pico/cyw43_arch.h"

// Pico W / Pico 2W Specific Defines
#define PICO_POWER_SAMPLE_COUNT 16
#define PICO_VSYS_PIN 29
#define PICO_FIRST_ADC_PIN 26

// Standard conversion factor for 12-bit ADC
#define CONVERSION_FACTOR (3.3f / (1 << 12))

// Store the active battery type
static battery_type_t current_battery_type = BATTERY_TYPE_LIPO_LINEAR;

// // Store the smoothed voltage across function calls
static float filtered_voltage = 0.0f;

// --- NiMH Curve Definitions ---
typedef struct {
    float voltage;
    uint8_t percentage;
} battery_curve_point_t;

// Estimated discharge curve for a 4-cell NiMH pack
static const battery_curve_point_t nimh_4cell_curve[] = {
    {5.60f, 100},
    {5.20f, 90},
    {5.00f, 80},
    {4.88f, 50},
    {4.80f, 20},
    {4.60f, 10},
    {4.00f, 0}
};
#define NUM_CURVE_POINTS (sizeof(nimh_4cell_curve) / sizeof(nimh_4cell_curve[0]))

// --- Initialization ---
void battery_init(battery_type_t type) {
    current_battery_type = type;
    adc_init();
}

float battery_get_voltage(void) {
    // Wake up the CYW43 chip to ensure accurate VSYS reading
    cyw43_arch_gpio_get(CYW43_WL_GPIO_VBUS_PIN);

    // Setup ADC for VSYS pin
    adc_gpio_init(PICO_VSYS_PIN);
    adc_select_input(PICO_VSYS_PIN - PICO_FIRST_ADC_PIN);

    // Lock CYW43 architecture to prevent BLE background tasks from interfering
    cyw43_thread_enter();

    adc_fifo_setup(true, false, 0, false, false);
    adc_run(true);

    // Discard the initial low/unstable values
    int ignore_count = PICO_POWER_SAMPLE_COUNT;
    while (!adc_fifo_is_empty() || ignore_count-- > 0) {
        (void)adc_fifo_get_blocking();
    }

    // Read multiple samples into vsys accumulator
    uint32_t vsys = 0;
    for(int i = 0; i < PICO_POWER_SAMPLE_COUNT; i++) {
        uint16_t val = adc_fifo_get_blocking();
        vsys += val;
    }

    // Clean up ADC state
    adc_run(false);
    adc_fifo_drain();

    // Unlock CYW43 architecture
    cyw43_thread_exit();

    // Calculate the instant voltage
    vsys /= PICO_POWER_SAMPLE_COUNT;
    float instant_voltage = vsys * 3 * CONVERSION_FACTOR;

    // --- EXPONENTIAL MOVING AVERAGE (EMA) FILTER ---
    if (filtered_voltage == 0.0f) {
        // First run: initialize the filter to the current reading
        filtered_voltage = instant_voltage; 
    } else {
        // Smoothing factor (Alpha). 
        // 0.1 means: Trust the new reading 10%, trust the historical average 90%.
        // Lower alpha = smoother, but slower to update.
        const float alpha = 0.1f; 
        filtered_voltage = (alpha * instant_voltage) + ((1.0f - alpha) * filtered_voltage);
    }

    return filtered_voltage;
}

// --- Calculation Helpers ---
static uint8_t calc_lipo_linear(float voltage) {
    const float max_volts = 4.2f;
    const float min_volts = 3.0f;

    if (voltage >= max_volts) return 100;
    if (voltage <= min_volts) return 0;

    return (uint8_t)((voltage - min_volts) / (max_volts - min_volts) * 100);
}

static uint8_t calc_nimh_curve(float voltage) {
    if (voltage >= nimh_4cell_curve[0].voltage) return 100;
    if (voltage <= nimh_4cell_curve[NUM_CURVE_POINTS - 1].voltage) return 0;

    for (int i = 0; i < NUM_CURVE_POINTS - 1; i++) {
        if (voltage <= nimh_4cell_curve[i].voltage && voltage > nimh_4cell_curve[i+1].voltage) {
            float v_high = nimh_4cell_curve[i].voltage;
            float v_low = nimh_4cell_curve[i+1].voltage;
            uint8_t p_high = nimh_4cell_curve[i].percentage;
            uint8_t p_low = nimh_4cell_curve[i+1].percentage;

            float ratio = (voltage - v_low) / (v_high - v_low);
            return p_low + (uint8_t)(ratio * (p_high - p_low));
        }
    }
    return 0; // Fallback
}

// --- Main Interface ---
uint8_t battery_get_percentage(void) {
    float voltage = battery_get_voltage();

    switch (current_battery_type) {
        case BATTERY_TYPE_NIMH_4CELL:
            return calc_nimh_curve(voltage);
        case BATTERY_TYPE_LIPO_LINEAR:
        default:
            return calc_lipo_linear(voltage);
    }
}