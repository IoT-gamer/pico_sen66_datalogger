#ifndef BATTERY_H
#define BATTERY_H

#include <stdint.h>

// Define supported battery chemistries
typedef enum {
    BATTERY_TYPE_LIPO_LINEAR, // 1S LiPo or Li-Ion (Max 4.2V, Min 3.0V)
    BATTERY_TYPE_NIMH_4CELL   // 4-cell NiMH pack (Max 5.6V, Min 4.0V)
} battery_type_t;

/**
 * @brief Initialize the ADC for battery reading and set the chemistry type.
 * @param type The type of battery connected to VSYS.
 */
void battery_init(battery_type_t type);

/**
 * @brief Reads the VSYS voltage and converts it to a percentage based on the selected chemistry.
 * @return Battery percentage (0-100).
 */
uint8_t battery_get_percentage(void);

/**
 * @brief Reads the raw voltage.
 * @return Voltage in Volts.
 */
float battery_get_voltage(void);

#endif // BATTERY_H