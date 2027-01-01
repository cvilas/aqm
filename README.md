# Air Quality Monitor (AQM)

## Brief

A _utility_ project to monitor domestic/indoor air quality. The device functions as a web server. 
Builtin battery offers portability. Software is a single small C++26 program with no library 
dependencies, designed to use little power: it sleeps unless a sample is due or a client needs attention.

**Hardware assembly** <br>
![Hardware assemnly](./docs/hw.jpg)

**Web browser interface** (`http://<ip-address>:8080`)<br>
![Browser interface](./docs/screenshot.png)

## Components

| Component | Interface |
|---|---|
| Sensirion SEN66 (CO₂, PM, VOC, NOx, T, RH) [[info](https://sensirion.com/products/catalog/SEN66)] | I²C bus 1, addr 0x6B |
| Waveshare UPS HAT (C) [[info](https://www.waveshare.com/wiki/UPS_HAT_(C))] | I²C bus 1, addr 0x43 |
| Raspberry Pi Zero 2 W [[info](https://www.raspberrypi.com/products/raspberry-pi-zero-2-w/)] | – |

## Software layout

```
src/
  main.cpp             – entry point and event loop
  frame.h              – the data model, and its conversion to JSON by reflection
  sampler.h            – keeps the sensor running; recovers it from failure
  sen66.h/cpp          – SEN66 driver
  ups.h/cpp            – UPS HAT INA219 driver
  i2c.h/cpp            – Linux I²C device
  pressure.h/cpp       – Open-Meteo client for ambient pressure (CO₂ compensation)
  web_server.h/cpp     – HTTP server; streams readings as server-sent events
  simulated_sensor.h   – stand-in for the SEN66, for development without hardware
  unique_fd.h          – RAII file descriptor
  index.html           – Chart.js real-time dashboard, embedded in the program
tests/                 – unit tests
```

## Build

Requires GCC 16 (C++26 reflection and contracts) and CMake 4.3. See
[installing toolchains on Pi OS](https://github.com/cvilas/grape/blob/main/modules/rpi/docs/toolchains.md).
The `curl` program is needed at runtime, only for pressure compensation.

The C++ runtime library is linked statically, so its static version must be installed:

```bash
# Fedora
sudo dnf install libstdc++-static

# Debian-based (usually not needed)
sudo apt install libstdc++-16-dev
```

Build and run the tests:

```bash
cmake -B build
cmake --build build
ctest --test-dir build
```

Compiling needs about 300 MB of memory per job. On the Pi, build with `-j1`.

## Run

```bash
# Enable I²C, once
sudo raspi-config  # Interfacing → I2C → Yes
sudo reboot

# Run with CO₂ pressure compensation (recommended)
./build/aqm --lat 51.5074 --lon -0.1278

# Run without pressure compensation (sensor defaults to 1013 hPa)
./build/aqm

# Run without hardware, using simulated sensor data
./build/aqm --simulate
```

Open `http://<pi-address>:8080` in a web browser. For raw data, `curl -N http://<pi-address>:8080/events`.

## Run as a systemd service (auto-start on boot)

```bash
# 1. Edit aqm.service – set User, WorkingDirectory, ExecStart to match your Pi
#    Already configured for: User=vilas, /home/vilas/projects/aqm
nano aqm.service

# 2. Install and enable
sudo cp aqm.service /etc/systemd/system/
sudo systemctl daemon-reload
sudo systemctl enable aqm        # start on every boot
sudo systemctl start aqm         # start right now

# Useful commands
sudo systemctl status aqm        # check it is running
journalctl -u aqm -f             # tail live logs
sudo systemctl restart aqm       # apply config changes
sudo systemctl stop aqm          # stop without disabling
sudo systemctl disable aqm       # stop starting on boot
```

The service file requires `network-online.target` to be reached before starting,
so the Open-Meteo pressure fetch has a working network connection on boot.

> **Note** – `network-online.target` is not enabled by default on Raspberry Pi OS.
> Enable it once:
> ```bash
> sudo systemctl enable systemd-networkd-wait-online.service
> # or, if using NetworkManager:
> sudo systemctl enable NetworkManager-wait-online.service
> ```

## Troubleshooting

If the dashboard is unreachable, check whether the Pi itself responds to `ping`.

- **It does not**: WiFi power saving is a likely cause. Turn it off:
  ```bash
  sudo iw dev wlan0 set power_save off   # until the next reboot
  # Permanently, if using NetworkManager:
  sudo nmcli connection modify <connection-name> 802-11-wireless.powersave 2
  ```
- **It does**: see `journalctl -u aqm`. The application restarts the sensor if it goes
  silent, and systemd restarts the application if it exits or hangs.

## Architecture

```mermaid
flowchart LR
    SEN["SEN66 · I²C 0x6B"] -->|"1 Hz"| LOOP
    UPS["UPS HAT / INA219 · I²C 0x43"] -->|"every 10 s"| LOOP
    OM(["Open-Meteo · HTTPS"]) -->|"surface pressure, hourly, via curl"| LOOP
    subgraph AQM["aqm (single thread)"]
        LOOP["event loop"] -->|"frame"| WEB["web server · port 8080<br>GET / · GET /events"]
        WEB --- HIST[("1 hour history<br>32 bytes/frame")]
    end
    WEB -->|"server-sent events"| USER(["browser"])
```

### Severity colour bands

Derived from Sensirion SEN6x datasheet (PS_DS_SEN6x.pdf), IAQ Brochure, and Sensirion VOC/NOx Index application notes.

| Parameter | 🟢 Good | 🟡 Moderate | 🟠 Poor | 🔴 Unhealthy | Source |
|---|---|---|---|---|---|
| CO₂ (ppm) | ≤ 600 | ≤ 1000 | ≤ 1500 | > 1500 | IAQ brochure: sleep effects at 750–1000, cognitive decline at ~950, deep-sleep disruption at 1300 |
| PM1.0 (µg/m³) | ≤ 5 | ≤ 15 | ≤ 30 | > 30 | Scaled from PM2.5 |
| PM2.5 (µg/m³) | ≤ 10 | ≤ 25 | ≤ 50 | > 50 | EU annual limit 25, WHO 24 h guideline 15 |
| PM4.0 (µg/m³) | ≤ 15 | ≤ 35 | ≤ 70 | > 70 | Scaled from PM2.5 |
| PM10 (µg/m³) | ≤ 20 | ≤ 45 | ≤ 100 | > 100 | WHO 24 h 45, EU daily limit 50 |
| VOC Index | ≤ 100 | ≤ 150 | ≤ 250 | > 250 | 100 = baseline; Sensirion recommends air-purifier trigger at > 150 |
| NOx Index | ≤ 20 | ≤ 50 | ≤ 150 | > 150 | 1 = baseline; Sensirion recommends air-purifier trigger at > 20 |
| Temperature (°C) | 20–25 | 17–28 | 14–32 | outside 14–32 | IAQ brochure: comfortable range 20–25 °C |
| Humidity (%RH) | 40–60 | 30–70 | 20–80 | outside 20–80 | IAQ brochure: comfortable range 40–60 %RH |
