#include <stdio.h>
#include <string.h>
#include "btstack.h"
#include "pico/cyw43_arch.h"
#include "pico/stdlib.h"
#include "pico/aon_timer.h"
#include "pico/time.h"
#include <time.h> 

// --- Project Modules ---
#include "ble_server.h"
#include "sd_logger.h"
#include "sen66_i2c.h"
#include "sensirion_common.h"
#include "sensirion_i2c_hal.h"
#include "battery.h"

extern void ble_server_notify_sen66(air_quality_reading_t *reading);

#include "sensors_datalogger.h"

// --- Configuration ---
#define LED_QUICK_FLASH_DELAY_MS 100 
#define LED_SLOW_FLASH_DELAY_MS 1000 

#define SYNC_TIMEOUT_MS 30000            // 30 seconds for initial RTC sync
#define LOG_INTERVAL_MS (15 * 60 * 1000) // 15 minutes
#define LIVE_UPDATE_INTERVAL_MS 5000     // 5 seconds for live update

// --- Global State ---
static btstack_packet_callback_registration_t hci_event_callback_registration;
static btstack_timer_source_t heartbeat; 
static btstack_timer_source_t server_advertisement_timer;
static btstack_timer_source_t live_update_timer;

// Forward declaration from ble_server.c/h
extern void ble_server_start_advertising(void); 
extern void ble_server_stop_advertising(void);
extern bool ble_server_is_rtc_synced(void);
extern hci_con_handle_t ble_server_get_con_handle(void);

// Function Prototypes from battery.c/h
extern void ble_server_notify_battery(uint8_t percentage);

// --- Function Declarations ---
static void hci_event_handler(uint8_t packet_type, uint16_t channel, uint8_t *packet, uint16_t size);
static void heartbeat_handler(struct btstack_timer_source *ts);
static void server_timeout_handler(struct btstack_timer_source *ts);
static void enter_server_mode(void);
static void run_sensor_read_and_log(void);
static void live_update_handler(struct btstack_timer_source *ts);

static bool get_filtered_sen66_reading(air_quality_reading_t *filtered_reading) {
    // Static variables persist their values across function calls
    static float ema_pm1p0 = -1.0f;
    static float ema_pm2p5 = -1.0f;
    static float ema_pm4p0 = -1.0f;
    static float ema_pm10p0 = -1.0f;

    // Alpha determines how much to trust the NEW reading vs the OLD average.
    // 0.2f means 20% new reading, 80% historical average. 
    const float alpha = 0.2f;

    air_quality_reading_t raw = {0};
    int16_t err = sen66_read_measured_values_as_integers(
        &raw.mass_concentration_pm1p0,
        &raw.mass_concentration_pm2p5,
        &raw.mass_concentration_pm4p0,
        &raw.mass_concentration_pm10p0,
        &raw.ambient_humidity,
        &raw.ambient_temperature,
        &raw.voc_index,
        &raw.nox_index,
        &raw.co2);

    if (err != 0) {
        return false; // Read failed
    }

    // Initialize the filter on the very first successful read
    if (ema_pm2p5 < 0.0f) {
        ema_pm1p0 = (float)raw.mass_concentration_pm1p0;
        ema_pm2p5 = (float)raw.mass_concentration_pm2p5;
        ema_pm4p0 = (float)raw.mass_concentration_pm4p0;
        ema_pm10p0 = (float)raw.mass_concentration_pm10p0;
    } else {
        // Apply Exponential Moving Average (EMA)
        ema_pm1p0 = (alpha * raw.mass_concentration_pm1p0) + ((1.0f - alpha) * ema_pm1p0);
        ema_pm2p5 = (alpha * raw.mass_concentration_pm2p5) + ((1.0f - alpha) * ema_pm2p5);
        ema_pm4p0 = (alpha * raw.mass_concentration_pm4p0) + ((1.0f - alpha) * ema_pm4p0);
        ema_pm10p0 = (alpha * raw.mass_concentration_pm10p0) + ((1.0f - alpha) * ema_pm10p0);
    }

    // Copy the smoothed PM values into the output struct (rounding to nearest integer)
    filtered_reading->mass_concentration_pm1p0 = (uint16_t)(ema_pm1p0 + 0.5f);
    filtered_reading->mass_concentration_pm2p5 = (uint16_t)(ema_pm2p5 + 0.5f);
    filtered_reading->mass_concentration_pm4p0 = (uint16_t)(ema_pm4p0 + 0.5f);
    filtered_reading->mass_concentration_pm10p0 = (uint16_t)(ema_pm10p0 + 0.5f);

    // Pass through the environmental and gas readings un-filtered (they change slowly by nature)
    filtered_reading->ambient_humidity = raw.ambient_humidity;
    filtered_reading->ambient_temperature = raw.ambient_temperature;
    filtered_reading->voc_index = raw.voc_index;
    filtered_reading->nox_index = raw.nox_index;
    filtered_reading->co2 = raw.co2;

    return true;
}

/**
 * @brief Performs the sensor read and BLE notification.
 * (Runs every 5 seconds while connected)
 */
static void run_sensor_read_and_notify(void) {
    air_quality_reading_t current_reading = {0};
    
    if (get_filtered_sen66_reading(&current_reading)) {
        ble_server_notify_sen66(&current_reading);
    }

    // --- Battery Logic ---
    uint8_t bat_percent = battery_get_percentage();
    ble_server_notify_battery(bat_percent);
    // Optional: Print to console for debug
    // printf("Battery: %d%%\n", bat_percent);
}

/**
 * @brief Performs the sensor read, data parsing, and LOGGING.
 * (Runs every 15 mins by default)
 */
static void run_sensor_read_and_log(void) {
    air_quality_reading_t current_reading = {0};

    if (get_filtered_sen66_reading(&current_reading)) {
        // Console Debug Output
        printf("Log Cycle -> PM1.0: %u | PM2.5: %u | PM4.0: %u | PM10: %u | VOC: %i | NOx: %i | CO2: %u | T: %i | H: %i\n",
               current_reading.mass_concentration_pm1p0,
               current_reading.mass_concentration_pm2p5,
               current_reading.mass_concentration_pm4p0,
               current_reading.mass_concentration_pm10p0,
               current_reading.voc_index,
               current_reading.nox_index,
               current_reading.co2,
               current_reading.ambient_temperature,
               current_reading.ambient_humidity);
               
        // Log Combined Data to SD Card
        sd_logger_log_reading(&current_reading);
    } else {
        printf("SEN66 read failed.\n");
    }
}

/**
 * @brief Handles the 5-second timer cycle while connected.
 */
static void live_update_handler(struct btstack_timer_source *ts) {
    run_sensor_read_and_notify();

    if (ble_server_get_con_handle() != HCI_CON_HANDLE_INVALID) {
        btstack_run_loop_set_timer(ts, LIVE_UPDATE_INTERVAL_MS);
        btstack_run_loop_add_timer(ts); 
    }
}

/**
 * @brief Enters the default "server" state.
 */ 
static void enter_server_mode(void){
    btstack_run_loop_remove_timer(&server_advertisement_timer);

    bool rtc_synced = ble_server_is_rtc_synced();
    uint32_t timeout_ms = rtc_synced ? LOG_INTERVAL_MS : SYNC_TIMEOUT_MS;

    if (rtc_synced) {
        printf("Entering server mode. Waiting %lu mins for next log cycle...\n", LOG_INTERVAL_MS / 60000);
    } else {
        printf("Entering server mode. Advertising for RTC sync (%lus)...\n", SYNC_TIMEOUT_MS / 1000);
    }    

    ble_server_start_advertising();
    
    btstack_run_loop_set_timer_handler(&server_advertisement_timer, server_timeout_handler);
    btstack_run_loop_set_timer(&server_advertisement_timer, timeout_ms);
    btstack_run_loop_add_timer(&server_advertisement_timer); 
}

/**
 * @brief Handles the server mode timeout.
 */
static void server_timeout_handler(struct btstack_timer_source *ts) {
    UNUSED(ts);
    
    ble_server_stop_advertising();

    if (ble_server_is_rtc_synced()) {
        printf("Server mode timed out, RTC is synced. Starting sensor read.\n");
        run_sensor_read_and_log();
        enter_server_mode();
    } else {
        enter_server_mode();
    }
}

/**
 * @brief HCI Event Handler for BLE events.
 */
static void hci_event_handler(uint8_t packet_type, uint16_t channel, uint8_t *packet, uint16_t size) {
    UNUSED(size);
    UNUSED(channel); 
    bd_addr_t local_addr;
    if (packet_type != HCI_EVENT_PACKET) return;

    uint8_t event_type = hci_event_packet_get_type(packet);

    switch(event_type){
        case BTSTACK_EVENT_STATE:
            if (btstack_event_state_get_state(packet) == HCI_STATE_WORKING) {
                gap_local_bd_addr(local_addr);
                printf("BTstack up and running on %s.\n", bd_addr_to_str(local_addr)); 
                enter_server_mode();
            }
            break;

        case HCI_EVENT_LE_META:
            switch (hci_event_le_meta_get_subevent_code(packet)) {
                case HCI_SUBEVENT_LE_CONNECTION_COMPLETE:
                    printf("Client connected to our server. Staying in server mode.\n");
                    btstack_run_loop_remove_timer(&server_advertisement_timer); 
                    ble_server_handle_hci_event(packet_type, channel, packet, size); 
                    
                    btstack_run_loop_remove_timer(&live_update_timer);
                    btstack_run_loop_set_timer_handler(&live_update_timer, live_update_handler);
                    btstack_run_loop_set_timer(&live_update_timer, 1); 
                    btstack_run_loop_add_timer(&live_update_timer);
                    break;
                default:
                    break;
            }
            break;

        case HCI_EVENT_DISCONNECTION_COMPLETE:
            { 
                hci_con_handle_t disconnected_handle = hci_event_disconnection_complete_get_connection_handle(packet);
                if (ble_server_get_con_handle() == disconnected_handle){
                    extern void ble_server_set_con_handle(hci_con_handle_t handle);
                    ble_server_set_con_handle(HCI_CON_HANDLE_INVALID);
                    printf("Client disconnected from our server.\n"); 
                    btstack_run_loop_remove_timer(&live_update_timer);
                }
                
                if (ble_server_get_con_handle() == HCI_CON_HANDLE_INVALID)
                {
                    printf("All connections closed. Re-entering server mode.\n");
                    enter_server_mode(); 
                }
            }
            break;

        default:
            break;
    }
}

/**
 * @brief Heartbeat LED Handler.
 */
static void heartbeat_handler(struct btstack_timer_source *ts) {
    static bool quick_flash;
    static bool led_on = true; 

    led_on = !led_on;
    bool is_connected = ble_server_get_con_handle() != HCI_CON_HANDLE_INVALID;
    cyw43_arch_gpio_put(CYW43_WL_GPIO_LED_PIN, led_on);

    if (is_connected && led_on) {
        quick_flash = !quick_flash;
    } else if (!is_connected) {
        quick_flash = false;
    }

    btstack_run_loop_set_timer(ts, (led_on || quick_flash) ? LED_QUICK_FLASH_DELAY_MS : LED_SLOW_FLASH_DELAY_MS); 
    btstack_run_loop_add_timer(ts);
}

int main() {
    stdio_init_all();
    sleep_ms(2000); // Wait for stdio

    // Initialize battery monitor and tell it we are using NiMH
    battery_init(BATTERY_TYPE_NIMH_4CELL);

    // --- Initialize SEN66 Sensor ---
    printf("Initializing SEN66 Sensor...\n");
    sensirion_i2c_hal_init();
    sen66_init(SEN66_I2C_ADDR_6B);

    int16_t err = sen66_device_reset();
    if (err != 0) {
        printf("Failed to reset SEN66 (Err: %i). Check wiring!\n", err);
    } else {
        printf("SEN66 reset OK.\n");
    }
    
    // Wait for sensor to boot after reset
    sensirion_i2c_hal_sleep_usec(1200000); 

    err = sen66_start_continuous_measurement();
    if (err != 0) {
        printf("Failed to start SEN66 measurement (Err: %i)\n", err);
    } else {
        printf("SEN66 continuous measurement started.\n");
    }

    // --- Initialize RTC / POWMAN Timer using AON API ---
    printf("Initializing AON Timer Abstraction...\n");
    aon_timer_start_with_timeofday(); 
    printf("AON Timer initialized. Waiting for time sync from app...\n");

    printf("--- Pico W SEN66 Datalogger ---\n");
    
    // --- Initialize SD Logger ---
    sd_logger_init();

    if (cyw43_arch_init()) {
        printf("failed to initialise cyw43_arch\n");
        return -1;
    }

    cyw43_arch_disable_sta_mode(); 

    l2cap_init();
    sm_init();
    sm_set_io_capabilities(IO_CAPABILITY_NO_INPUT_NO_OUTPUT);
    
    ble_server_init(hci_event_handler); 

    hci_event_callback_registration.callback = &hci_event_handler;
    hci_add_event_handler(&hci_event_callback_registration);

    heartbeat.process = &heartbeat_handler; 
    btstack_run_loop_set_timer(&heartbeat, LED_SLOW_FLASH_DELAY_MS);
    btstack_run_loop_add_timer(&heartbeat); 

    hci_power_control(HCI_POWER_ON);
    
    btstack_run_loop_execute();
    return 0;
}