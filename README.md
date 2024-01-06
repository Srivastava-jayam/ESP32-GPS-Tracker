# ESP32 GPS Tracker

By Jayam Srivastava

A GPS tracker that keeps its readings when the network or power fails. Each reading is saved to flash first and marked as sent once the MQTT server confirms it. After an outage the backlog is sent in order.

## Parts

- ESP32 DevKit (4 MB flash)
- NEO-6M GPS module
- Quectel EC200U board with SIM and LTE antenna
- 18650 cell with protection and charger
- Separate supply for the modem with 1000 µF capacitors

## Wiring

| ESP32 | To |
|---|---|
| GPIO16 | GPS TX |
| GPIO17 | GPS RX |
| GPIO26 | Modem TX |
| GPIO27 | Modem RX |
| GPIO4 | Modem PWRKEY, through an NPN transistor |
| GND | Common ground |

The EC200U uses 1.8 V logic, so add a level shifter if the board has none.

## Build

Needs ESP-IDF 5.1.

    idf.py set-target esp32
    idf.py menuconfig
    idf.py flash monitor

Set the server, login and APN under `Tracker` in menuconfig. Wi-Fi can be used instead of LTE.

## Server

Add a login with `mosquitto_passwd`, run Mosquitto 2 with `server/mosquitto.conf`, then:

    pip install -r server/requirements.txt
    python server/collect.py --user name

The password is read from `MQTT_PASS`. Readings are saved to `readings.db`. Use `--report` to list missing ones.

## Tests

    make -C test
