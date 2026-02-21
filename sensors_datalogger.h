#ifndef SENSORS_DATALOGGER_H
#define SENSORS_DATALOGGER_H

#include <stdint.h>

typedef struct {
    uint16_t mass_concentration_pm1p0;
    uint16_t mass_concentration_pm2p5;
    uint16_t mass_concentration_pm4p0;
    uint16_t mass_concentration_pm10p0;
    int16_t ambient_humidity;
    int16_t ambient_temperature;
    int16_t voc_index;
    int16_t nox_index;
    uint16_t co2;
} air_quality_reading_t;

#endif