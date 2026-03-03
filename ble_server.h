#ifndef BLE_SERVER_H
#define BLE_SERVER_H

#include "btstack.h"
#include <stdbool.h>
#include "sensors_datalogger.h" // Needed for air_quality_reading_t

/**
 * @brief Initialize the ATT server with the profile data and callbacks.
 * @param att_packet_handler The main HCI event handler to register with the ATT server.
 */
void ble_server_init(btstack_packet_handler_t att_packet_handler);

/**
 * @brief Start advertising the Pico as a peripheral.
 */
void ble_server_start_advertising(void);

/**
 * @brief Stop advertising.
 */
void ble_server_stop_advertising(void);

/**
 * @brief Check if the RTC has been synced by a client.
 * @return true if synced, false otherwise.
 */
bool ble_server_is_rtc_synced(void);

/**
 * @brief Handle HCI events related to the server role (connection, disconnection).
 */
void ble_server_handle_hci_event(uint8_t packet_type, uint16_t channel, uint8_t *packet, uint16_t size);

/**
 * @brief Sends a BLE notification with the unified SEN66 sensor values.
 * Payload is 18 bytes (9 x uint16_t/int16_t).
 */
void ble_server_notify_sen66(air_quality_reading_t *reading);

/**
 * @brief Sends a BLE notification with the battery percentage.
 * Payload is 1 byte (uint8_t).
 */
void ble_server_notify_battery(uint8_t percentage);

// --- State Management Functions ---
hci_con_handle_t ble_server_get_con_handle(void);
void ble_server_set_con_handle(hci_con_handle_t handle);

#endif // BLE_SERVER_H