# Pico 2 W SEN66 Air Quality Datalogger

This project implements a standalone Air Quality Monitor using a **Raspberry Pi Pico 2 W**. It utilizes a single, highly integrated sensor to monitor particulate matter, gaseous pollutants, and environmental conditions:

* **[Sensirion SEN66](https://sensirion.com/products/catalog/SEN66):** An all-in-one environmental sensor node measuring PM1.0, PM2.5, PM4.0, PM10.0, VOC, NOx, CO2, Temperature, and Humidity.

The device logs data to an **SD Card** every 15 minutes and acts as a **BLE Peripheral** to communicate with a mobile client for live readings, file transfer, and time synchronization.

## Features

* **Particulate Monitoring:** Reads mass concentration for PM1.0, PM2.5, PM4.0, and PM10.0 (µg/m³).
* **Gas Monitoring:** Reads VOC index, NOx index, and CO2 concentration (ppm).
* **Environmental Monitoring:** Reads ambient Temperature (°C) and Relative Humidity (%RH).
* **Power Monitoring:** Measures VSYS voltage to report battery percentage, featuring selectable chemistry profiles (linear LiPo/Li-Ion or a specialized discharge curve for 4-cell NiMH packs).
* **SD Card Logging:** Logs combined sensor data every 15 minutes to daily CSV files (e.g., `2025-10-30.txt`).
* **BLE Connectivity:**
    * **Live Updates:** Notifies connected clients of all 9 SEN66 environmental metrics every 5 seconds.
    * **File Transfer:** Allows clients to request and stream logged files wirelessly.
    * **RTC Synchronization:** Syncs the Pico's internal clock via BLE for accurate timestamps.
    * **Sensor Maintenance:** Triggers the SEN66 internal fan cleaning procedure remotely via command.
* **Low Power Design:** Uses the Pico's AON (Always-on) Timer for scheduling.

*(Note: the AON timer is only compatible with the RP2350-based Pico 2 W, not the original RP2040 Pico W)* 

## Hardware Requirements

* **MCU:** Raspberry Pi Pico 2 W.
* **Sensor:** Sensirion SEN66 Environmental Sensor Node.
* **Storage:** SD Card Module (SPI Interface) + MicroSD Card (Formatted FAT32).
* **Power:** Configured for 4-cell NiMH battery pack or standard 1S LiPo/Li-Ion via VSYS.

*(Note: for 4-cell NiMH, Since 5.6V is slightly above the 5.5V absolute max rating of the Pico's RT6150 buck-boost converter, you might consider letting the batteries rest for an hour after pulling them off the charger so their "surface charge" burns off down to ~5.4V before plugging them in!)

## Wiring Guide

### SEN66 Sensor (I2C0)
The SEN66 requires only a single I2C bus.

| Pin Function | Pico Pin | Sensor Pin |
| :--- | :--- | :--- |
| **I2C SDA** | `GPIO 4` | SDA |
| **I2C SCL** | `GPIO 5` | SCL |
| **Power** | `3V3(OUT)` | VDD (Requires 3.3V) |
| **Ground** | `GND` | GND |

**Note**: Pins 5 and 6 on the SEN66 are not connected (see [Setup Guide](https://github.com/Sensirion/embedded-i2c-sen66?tab=readme-ov-file#setup-guide) for details).

### SD Card (SPI1)
Standard SPI connection for data logging.

| SD Card Pin | Pico Pin | Description |
| :--- | :--- | :--- |
| **SCK** | `GPIO 10` | SPI Clock  |
| **MOSI** | `GPIO 11` | Master Out Slave In  |
| **MISO** | `GPIO 12` | Master In Slave Out  |
| **CS** | `GPIO 13` | Chip Select  |
| **VCC** | `3V3_OUT` | Power  |
| **GND** | `GND` | Ground  |

**Note:** Some SD card readers require 5V power.

## BLE Interface (GATT Profile)

The device advertises as "SEN66 Logger". Service UUID: `0xAAA0`.

| Characteristic | UUID | Type | Description |
| :--- | :--- | :--- | :--- |
| **RTC Sync** | `0xAAA1` | Write | Write 7 bytes: `[Year_H, Year_L, Month, Day, Hour, Min, Sec]`. |
| **Command** | `0xAAA2` | Write | Send `GET:<filename>`, `LIST`, or `CLEAN FAN`. |
| **File Stream** | `0xAAA3` | Notify | File content stream (64-byte chunks). Ends with `$$EOT$$`. |
| **Live SEN66 Data** | `0xAAA4` | Notify | 18 bytes (9x `int16_t`/`uint16_t`): `[PM1.0, PM2.5, PM4.0, PM10.0, Hum, Temp, VOC, NOx, CO2]` (Little Endian). |
| **Battery Level** | `0xAAA5` | Read / Notify | 1 byte (`uint8_t`): Battery percentage (`0-100`). |

**Note:** Temperature and Humidity in `0xAAA4` are transmitted as `int16_t` values scaled by 200 and 100 respectively, matching the Sensirion data sheet.

## Data Logging Format

Files are named `YYYY-MM-DD.txt`. The content is a CSV format:

```csv
YYYY-MM-DDTHH:MM:SS,PM1.0:<val>,PM2.5:<val>,PM4.0:<val>,PM10.0:<val>,T:<val>,H:<val>,VOC:<val>,NOx:<val>,CO2:<val>
```

Example:
```
2025-12-10T14:30:00,PM1.0:10,PM2.5:15,PM4.0:16,PM10.0:18,T:5080,H:4550,VOC:120,NOx:10,CO2:850
```

## Build and Flash

1. Use VSCode with the official [Pico extension](https://marketplace.visualstudio.com/items?itemName=raspberry-pi.raspberry-pi-pico) for easier building and flashing.

2. `Ctlr+Shift+P` -> `CMake: Configure`

3. Click `Compile` in bottom bar.

4. Put your Pico 2 W into BOOTSEL mode (hold the BOOTSEL button while plugging it in).

5. Click `Run` in bottom bar to flash the firmware.

**Note:** Ensure your SD card is inserted into the SD card module before powering on the Pico 2 W.

## License
This project is licensed under the MIT License. See the [LICENSE](LICENSE) file for details.

## Acknowledgments
* [embedded-i2c-sen66](https://github.com/Sensirion/embedded-i2c-sen66) - Sensirion's official C driver for the SEN66 sensor.
* [no-OS-FatFS-SD-SDIO-SPI-RPi-Pico](https://github.com/carlk3/no-OS-FatFS-SD-SDIO-SPI-RPi-Pico) - A simple FATFS SD card driver for the Raspberry Pi Pico.
* [pico-examples](https://github.com/raspberrypi/pico-examples)
    - [read_vsys](https://github.com/raspberrypi/pico-examples/tree/master/adc/read_vsys)
    - [ble standalone](https://github.com/raspberrypi/pico-examples/tree/master/pico_w/bt/standalone)