#include "ble_server.h"
#include "sen66_i2c.h"
#include <stdio.h>
#include <string.h>
#include "btstack.h"
#include "pico/util/datetime.h"
#include "pico/aon_timer.h"
#include <time.h> 
#include "datalogger.h" // Generated from datalogger.gatt
#include "ff.h"         
#include "f_util.h"
#include "battery.h" 

#ifndef datetime_t
typedef struct {
    int16_t year;
    int8_t month;
    int8_t day;
    int8_t dotw;
    int8_t hour;
    int8_t min;
    int8_t sec;
} datetime_t;
#endif

// --- Server Role Globals ---
static hci_con_handle_t server_con_handle = HCI_CON_HANDLE_INVALID;
extern uint8_t const profile_data[]; // From datalogger.h
static bool rtc_is_synced = false;
static FIL streaming_file;
static bool is_streaming = false;
static btstack_timer_source_t stream_timer;

// Define our advertisement data
static uint8_t adv_data[] = {
    // Flags general discoverable
    0x02, BLUETOOTH_DATA_TYPE_FLAGS, 0x06,
    // Name: "SEN66 Logger"
    0x0D, BLUETOOTH_DATA_TYPE_COMPLETE_LOCAL_NAME, 'S', 'E', 'N', '6', '6', ' ', 'L', 'o', 'g', 'g', 'e', 'r',
    // List of 16-bit Service UUIDs
    0x03, BLUETOOTH_DATA_TYPE_COMPLETE_LIST_OF_16_BIT_SERVICE_CLASS_UUIDS, 0xA0, 0xAA, 
};
static const uint8_t adv_data_len = sizeof(adv_data); 

#define STREAM_CHUNK_SIZE 64 
static uint8_t stream_buffer[STREAM_CHUNK_SIZE];

// --- Private Function Declarations ---
static void stream_timer_handler(btstack_timer_source_t *ts);
static uint16_t att_read_callback(hci_con_handle_t connection_handle, uint16_t att_handle, uint16_t offset, uint8_t * buffer, uint16_t buffer_size);
static int att_write_callback(hci_con_handle_t connection_handle, uint16_t att_handle, uint16_t transaction_mode, uint16_t offset, uint8_t *buffer, uint16_t buffer_size);

// --- Public Function Implementations ---

void ble_server_init(btstack_packet_handler_t att_packet_handler) {
    att_server_init(profile_data, att_read_callback, att_write_callback);
    att_server_register_packet_handler(att_packet_handler);
}

void ble_server_start_advertising(void) {
    printf("Starting BLE advertising...\n");
    uint16_t adv_int_min = 800; 
    uint16_t adv_int_max = 800;
    uint8_t adv_type = 0;
    bd_addr_t null_addr;
    memset(null_addr, 0, 6);
    gap_advertisements_set_params(adv_int_min, adv_int_max, adv_type, 0, null_addr, 0x07, 0x00); 
    assert(adv_data_len <= 31);
    gap_advertisements_set_data(adv_data_len, (uint8_t*) adv_data); 
    gap_advertisements_enable(1); 
}

void ble_server_stop_advertising(void) {
    gap_advertisements_enable(0);
}

bool ble_server_is_rtc_synced(void) {
    return rtc_is_synced;
}

hci_con_handle_t ble_server_get_con_handle(void) {
    return server_con_handle;
}

void ble_server_set_con_handle(hci_con_handle_t handle) {
    server_con_handle = handle;
    if (handle == HCI_CON_HANDLE_INVALID && is_streaming) {
        printf("Stream abort: Client disconnected.\n");
        is_streaming = false;
        f_close(&streaming_file);
        btstack_run_loop_remove_timer(&stream_timer);
    }
}

void ble_server_handle_hci_event(uint8_t packet_type, uint16_t channel, uint8_t *packet, uint16_t size) {
    UNUSED(packet_type);
    UNUSED(channel);
    UNUSED(size);
    
    if (hci_event_packet_get_type(packet) == HCI_EVENT_LE_META &&
        hci_event_le_meta_get_subevent_code(packet) == HCI_SUBEVENT_LE_CONNECTION_COMPLETE) {
        
        printf("Client connected to our server. Staying in server mode.\n");
        server_con_handle = hci_subevent_le_connection_complete_get_connection_handle(packet); 
        ble_server_stop_advertising(); 
    }
}

// Unified SEN66 Notification
void ble_server_notify_sen66(air_quality_reading_t *reading) {
    if (server_con_handle == HCI_CON_HANDLE_INVALID) return;

    // Payload: 9 values * 2 bytes = 18 bytes
    uint8_t buffer[18];
    
    little_endian_store_16(buffer, 0, reading->mass_concentration_pm1p0);
    little_endian_store_16(buffer, 2, reading->mass_concentration_pm2p5);
    little_endian_store_16(buffer, 4, reading->mass_concentration_pm4p0);
    little_endian_store_16(buffer, 6, reading->mass_concentration_pm10p0);
    
    // Cast int16_t to uint16_t for the bitwise storage function; 
    // the bits remain identical and the Flutter app will parse them back to signed.
    little_endian_store_16(buffer, 8, (uint16_t)reading->ambient_humidity);
    little_endian_store_16(buffer, 10, (uint16_t)reading->ambient_temperature);
    little_endian_store_16(buffer, 12, (uint16_t)reading->voc_index);
    little_endian_store_16(buffer, 14, (uint16_t)reading->nox_index);
    
    little_endian_store_16(buffer, 16, reading->co2);

    // Notify using characteristic AAA4 
    att_server_notify(server_con_handle, ATT_CHARACTERISTIC_0xAAA4_01_VALUE_HANDLE, buffer, sizeof(buffer));
}

// Battery Percentage Notification
void ble_server_notify_battery(uint8_t percentage) {
    if (server_con_handle == HCI_CON_HANDLE_INVALID) return;

    // Notify characteristic 0xAAA5
    att_server_notify(server_con_handle, ATT_CHARACTERISTIC_0xAAA5_01_VALUE_HANDLE, &percentage, 1);
}

// --- Private Functions (File Streaming) ---

static void stream_timer_handler(btstack_timer_source_t *ts) {
    if (!is_streaming) return;

    if (server_con_handle == HCI_CON_HANDLE_INVALID) {
        printf("Stream abort: Connection lost.\n");
        is_streaming = false;
        f_close(&streaming_file);
        return;
    }

    UINT bytes_read;
    FRESULT fr = f_read(&streaming_file, stream_buffer, STREAM_CHUNK_SIZE, &bytes_read);
    if (fr != FR_OK) {
        printf("Stream abort: File read error: %s\n", FRESULT_str(fr));
        is_streaming = false;
        f_close(&streaming_file);
        return;
    }

    if (bytes_read > 0) {
        att_server_notify(server_con_handle, ATT_CHARACTERISTIC_0xAAA3_01_VALUE_HANDLE, stream_buffer, bytes_read);
        btstack_run_loop_set_timer(ts, 15);
        btstack_run_loop_add_timer(ts);
    } else {
        printf("Stream complete. Sending EOT.\n");
        const char* eot_msg = "$$EOT$$";
        att_server_notify(server_con_handle, ATT_CHARACTERISTIC_0xAAA3_01_VALUE_HANDLE, (uint8_t*)eot_msg, strlen(eot_msg));
        is_streaming = false;
        f_close(&streaming_file);
    }
}

static void start_streaming_file(const char* filename) {
    if (is_streaming) {
        printf("Stream already in progress. Ignoring new request.\n");
        return;
    }
    
    if (server_con_handle == HCI_CON_HANDLE_INVALID) {
        printf("Stream error: No valid connection.\n");
        return;
    }

    FRESULT fr = f_open(&streaming_file, filename, FA_READ);
    if (fr != FR_OK) {
        printf("Failed to open file '%s': %s\n", filename, FRESULT_str(fr));
        return;
    }
    
    printf("Starting stream for file: %s\n", filename);
    is_streaming = true;
    btstack_run_loop_set_timer_handler(&stream_timer, stream_timer_handler);
    btstack_run_loop_set_timer(&stream_timer, 1);
    btstack_run_loop_add_timer(&stream_timer);
}

// --- Private Functions (ATT Callbacks) ---

static uint16_t att_read_callback(hci_con_handle_t connection_handle, uint16_t att_handle, uint16_t offset, uint8_t * buffer, uint16_t buffer_size) {
    UNUSED(connection_handle);
    UNUSED(att_handle); 
    UNUSED(offset); 
    UNUSED(buffer); 
    UNUSED(buffer_size); 
    return 0;
}

static int att_write_callback(hci_con_handle_t connection_handle, uint16_t att_handle, uint16_t transaction_mode, uint16_t offset, uint8_t *buffer, uint16_t buffer_size) {
    UNUSED(connection_handle);
    UNUSED(transaction_mode); 
    UNUSED(offset); 

    if (att_handle == ATT_CHARACTERISTIC_0xAAA1_01_VALUE_HANDLE) { 
        if (buffer_size != 7) {
            printf("RTC Write: Invalid buffer size. Expected 7, got %u\n", buffer_size);
            return 0; 
        }

        datetime_t t;
        t.year  = little_endian_read_16(buffer, 0); 
        t.month = buffer[2];
        t.day   = buffer[3]; 
        t.hour  = buffer[4];
        t.min   = buffer[5]; 
        t.sec   = buffer[6];
        t.dotw  = 0;

        printf("RTC Write: Received new time %04d-%02d-%02dT%02d:%02d:%02d\n",
                t.year, t.month, t.day, t.hour, t.min, t.sec);
                
        struct tm tm_struct = {0};
        tm_struct.tm_year = t.year - 1900;
        tm_struct.tm_mon  = t.month - 1;
        tm_struct.tm_mday = t.day;
        tm_struct.tm_hour = t.hour;
        tm_struct.tm_min  = t.min;
        tm_struct.tm_sec  = t.sec;
        
        bool success = aon_timer_set_time_calendar(&tm_struct);
        if (!success) { 
            printf("RTC Write: FAILED to set new time.\n");
        } else {
            printf("RTC Write: SUCCESS. RTC has been synced.\n");
            rtc_is_synced = true; 
        }
        return 0;
    }

    if (att_handle == ATT_CHARACTERISTIC_0xAAA2_01_VALUE_HANDLE) {
        char command_buffer[64];
        uint16_t len = btstack_min(buffer_size, sizeof(command_buffer) - 1);
        memcpy(command_buffer, buffer, len);
        command_buffer[len] = '\0'; 

        printf("Command received: %s\n", command_buffer);
        if (strncmp(command_buffer, "GET:", 4) == 0) {
            const char* filename = command_buffer + 4;
            start_streaming_file(filename);
        } else if (strncmp(command_buffer, "LIST", 4) == 0) {
            printf("File listing not yet implemented.\n");
        } else if (strncmp(command_buffer, "CLEAN_FAN", 9) == 0) {
            printf("Executing SEN66 Fan Cleaning...\n");
            int16_t err = sen66_start_fan_cleaning();
            if (err != 0) {
                printf("Fan cleaning command failed (Err: %i)\n", err);
            }
        }
        return 0;
    }

    // Handle Battery Read
    if (att_handle == ATT_CHARACTERISTIC_0xAAA5_01_VALUE_HANDLE) {
        if (buffer) {
            buffer[0] = battery_get_percentage();
        }
        return 1; // Return 1 byte
    }

    return 0;
}