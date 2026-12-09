# Zigbee LED Dimmer

A DIY single-channel Zigbee LED dimmer based on ESP32-H2. Designed for controlling a single-color, non-addressable LED strip through Zigbee2MQTT, using hardware PWM and an external MOSFET power stage.

## Features

- Native Zigbee connectivity and router operation.
- ON/OFF control and adjustable brightness.
- Hardware PWM with gamma correction.
- Brightness retention across power cycles using Zigbee SDK attribute persistence.
- Default power-on state: OFF.
- Automatic state and brightness synchronization after network startup.
- Automatic reporting configuration through Zigbee2MQTT.

## Device information

| Property | Value |
| --- | --- |
| Manufacturer | Zigbee Home |
| Model | ZH-LD-01 |
| Zigbee role | Router |
| Endpoint | 10 |
| Profile | Home Automation (0x0104) |
| Device type | Dimmable Light (0x0101) |
| Power | External supply |

## Hardware

- ESP32-H2 Super Mini.
- Single-color 12 V LED strip (intended load).
- External logic-compatible N-channel MOSFET power stage.
- Suitable 12 V supply and regulated supply for the ESP32-H2 board.

### PWM configuration

| Parameter | Value |
| --- | --- |
| Output pin | GPIO10 |
| Frequency | 977 Hz |
| Resolution | 10 bits |
| Duty range | 0–1023 |
| Zigbee brightness range | 0–254 |
| Gamma | 2.2 |
| Output polarity | Active high |

### Breadboard prototype

Connect GPIO10 through a 330 Ω resistor to the anode of a test LED. Connect the cathode to GND. This is the configuration used for firmware validation.

### LED strip power stage

The intended circuit uses a low-side N-channel MOSFET: strip positive to +12 V, strip negative to drain, source to common ground, and GPIO10 to a suitable gate-drive circuit. Use a gate pull-down to keep the MOSFET off during reset.

Do not connect 12 V to an ESP32 GPIO or its 3.3 V supply. The MOSFET and gate drive must be rated for the actual strip current and control voltage. The existing IRL3803 power stage is a candidate for reuse, but its operation with 3.3 V gate drive and the actual load has not yet been validated in this project.

## Firmware

### Requirements

- ESP-IDF v5.5.6 (tested toolchain).
- ESP Zigbee library 2.0.5.
- VS Code with the ESP-IDF extension (optional).

### Build and flash

Open the project in an ESP-IDF terminal:

```sh
idf.py set-target esp32h2
idf.py build
idf.py -p <PORT> flash monitor
```

Replace `<PORT>` with your board's serial port, for example `COM11` or `/dev/ttyACM0`. Alternatively, use **Build, Flash and Monitor** in VS Code.

Zigbee channel settings are available through `idf.py menuconfig`.

### Source structure

| File | Responsibility |
| --- | --- |
| `main/led_dimmer.c` | Zigbee stack, commissioning, attribute handling and startup reports |
| `main/led_dimmer.h` | Device identifiers and Zigbee configuration |
| `main/led_driver.c` | LEDC PWM, gamma correction and output control |
| `main/led_driver.h` | LED driver interface |
| `main/idf_component.yml` | Component dependencies |
| `main/Kconfig.projbuild` | Zigbee channel settings |
| `sdkconfig.defaults` | Default firmware configuration |
| `partitions.csv` | Flash partition layout |

## Zigbee2MQTT integration

Save the following external converter as `zh-ld-01.mjs` using the Zigbee2MQTT external converter interface:

```js
import * as m from 'zigbee-herdsman-converters/lib/modernExtend';

export default {
    zigbeeModel: ['ZH-LD-01'],
    model: 'ZH-LD-01',
    vendor: 'Zigbee Home',
    description: 'Single-channel LED dimmer',
    extend: [
        m.identify(),
        m.light({
            configureReporting: true,
        }),
    ],
};
```

Enable Permit join, power on a factory-new dimmer and wait for the interview to complete. Disable Permit join afterwards. Use Reconfigure if reporting configuration needs to be restored on an existing device.

The converter enables standard reporting for `genOnOff.onOff` and `genLevelCtrl.currentLevel`. With zigbee-herdsman-converters 26.125.0, the observed settings are:

| Attribute | Minimum interval | Maximum interval | Reportable change |
| --- | --- | --- | --- |
| `onOff` | 0 s | 65000 s | N/A |
| `currentLevel` | 5 s | 65000 s | 1 |

### MQTT control examples

Publish to `zigbee2mqtt/<friendly_name>/set`:

```json
{"state":"ON","brightness":127}
```

```json
{"state":"OFF"}
```

## Power recovery

The `CurrentLevel` attribute is marked persistent using the Zigbee SDK. The default `StartUpOnOff` value is OFF, while startup level and on-level settings use the previous level.

After successful network startup, a two-second timer requests reports for `onOff` and `currentLevel` through the Zigbee binding table. This synchronizes Zigbee2MQTT with the restored device state without requiring manual attribute reads.

## Project status

ON/OFF control, brightness adjustment, brightness persistence and startup synchronization have been verified on a breadboard LED. Both startup attribute reports have been confirmed in Zigbee2MQTT debug logs.

The actual LED strip power stage, extended stability, recovery from coordinator outages, and all optional Identify, Effects and power-on behavior modes have not yet been fully validated. Startup report retries are not implemented.
