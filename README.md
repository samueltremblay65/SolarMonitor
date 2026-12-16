# Solar Monitor

A wireless solar monitoring system built around two ESP32 boards that collects data from a Sol-Ark inverter and uploads it to a remote server.

The goal is simple: reliably monitor solar production, battery charge, and energy consumption without needing a permanent Wi-Fi connection on the transmitter.

## How It Works

The system uses two ESP32 boards:

### Transmitter
- Connects to the Sol-Ark Wi-Fi dongle.
- Reads inverter data using Modbus requests over HTTP.
- Collects battery state of charge, PV1/PV2 production, daily solar production, and daily load consumption.
- Disconnects from the Sol-Ark and switches to ESP-NOW Long Range.
- Sends the collected readings wirelessly to the receiver.

### Receiver
- Stays connected to the home Wi-Fi network.
- Receives readings from the transmitter using ESP-NOW Long Range.
- Forwards the data to a remote Node.js server over HTTPS.

## Project Structure

```text
SolarMonitor/
├── Transmitter/
│   ├── Transmitter.ino
│   └── secrets.h
│
└── Receiver/
    ├── Receiver.ino
    └── secrets.h
```
## Setup

Edit the secrets.h file with your home network and solar dongle credentials. Them, load the receiver into one ESP32 microcontroller, and the transmitter into the other. Place the transmitter near the solar dongle, and the receiver within your home in range of your home wifi router.   
