#include "battery.h"
#include "pico/stdlib.h"
#include "hardware/adc.h"

// Standard conversion for Pico W / Pico 2 W VSYS division (VSYS -> 1/3 divider -> ADC)
#define CONVERSION_FACTOR (3.0f * 3.3f / (1 << 12))

// Store the active battery type
static battery_type_t current_battery_type = BATTERY_TYPE_LIPO_LINEAR;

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
    adc_gpio_init(29);
    adc_select_input(3); // Input 3 is GPIO 29

    // Discard the first few readings as they can be unstable after switching mux
    for (int i = 0; i < 3; i++) {
        adc_read();
    }
    
    uint16_t raw = adc_read();
    return raw * CONVERSION_FACTOR;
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