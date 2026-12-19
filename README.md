# Zigbee LED Dimmer

[Русская версия](README.ru.md)

A DIY single-channel Zigbee LED dimmer based on ESP32-H2. Designed for controlling a single-color, non-addressable 12 V LED strip through Zigbee2MQTT, using hardware PWM and an external MOSFET power stage.

## Features

- Native Zigbee connectivity and router operation.
- ON/OFF control and adjustable brightness.
- Hardware PWM with gamma correction.
- Brightness retention across power cycles using Zigbee SDK attribute persistence.
- Default power-on state: OFF.
- Automatic state and brightness synchronization after network startup.
- Startup attribute report retries.
- Automatic reporting configuration through Zigbee2MQTT.
- Home Assistant integration through MQTT discovery.

## Device information

| Property | Value |
| --- | --- |
| Manufacturer | Zigbee Home |
| Model | ZH-LD-01 |
| Zigbee role | Router |
| Endpoint | 10 |
| Profile | Home Automation (0x0104) |
| Device type | Dimmable Light (0x0101) |
| Power | External 12 V supply |

## Hardware

| Component | Description |
| --- | --- |
| ESP32-H2 Super Mini | Zigbee controller and PWM output |
| IRL3803 | N-channel MOSFET, low-side switching |
| L7805 | 5 V linear voltage regulator |
| 100 Ω resistor | Series gate resistor |
| 10 kΩ resistor | Gate-to-source pull-down |
| 100 nF ceramic capacitor | Regulator output bypass |
| LED strip | Single-color, non-addressable, 12 V |
| Power supply | 12 V DC |

The assembled device uses a soldered prototyping board installed in an enclosure.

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

Connect GPIO10 through a 330 Ω resistor to the anode of a test LED. Connect the cathode to GND. This configuration was used for initial firmware validation.

### LED strip power stage

The implemented circuit uses a low-side N-channel MOSFET.

| Connection | Destination |
| --- | --- |
| Supply +12 V | LED strip positive and L7805 IN |
| LED strip negative | IRL3803 drain |
| IRL3803 source | Common GND |
| GPIO10 | IRL3803 gate through 100 Ω |
| IRL3803 gate | Source through 10 kΩ |
| L7805 GND | Common GND |
| L7805 OUT | ESP32-H2 board 5 V input |
| 100 nF capacitor | Between L7805 OUT and GND |
| ESP32-H2 GND | Common GND |

This describes the tested assembly, not a general-purpose reference design. Follow the regulator manufacturer's bypass capacitor recommendations when reproducing the circuit. Do not connect 12 V to an ESP32 GPIO or its 3.3 V supply.

The IRL3803 has been functionally tested with 3.3 V gate drive and the project's LED strips. Its on-resistance is not guaranteed at this gate voltage. Maximum supported load current and thermal limits have not been established. Regulator dissipation and MOSFET suitability must be evaluated for other loads and enclosure conditions.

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

Tested with Zigbee2MQTT 2.14.3 and zigbee-herdsman-converters 26.125.0.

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

The converter enables standard reporting for `genOnOff.onOff` and `genLevelCtrl.currentLevel`. The observed settings are:

| Attribute | Minimum interval | Maximum interval | Reportable change |
| --- | --- | --- | --- |
| `onOff` | 0 s | 65000 s | N/A |
| `currentLevel` | 5 s | 65000 s | 1 |

Verify that both clusters on endpoint 10 are bound to the coordinator. Automatic binding during a fresh interview with the final converter has not been independently verified.

### MQTT control examples

Publish to `zigbee2mqtt/<friendly_name>/set`:

```json
{"state":"ON","brightness":127}
```

```json
{"state":"OFF"}
```

## Home Assistant integration

Enable Home Assistant MQTT discovery in Zigbee2MQTT and configure the MQTT integration in Home Assistant. The dimmer is discovered as a light entity supporting ON/OFF and brightness control.

For example, a device named `stairs_2f_dimmer` is discovered as `light.stairs_2f_dimmer` by default.

The device can be used in dashboards, automations and Home Assistant light groups. Bidirectional state and brightness synchronization has been tested with Home Assistant 2025.1.

## Power recovery

The `CurrentLevel` attribute is marked persistent using the Zigbee SDK. The default `StartUpOnOff` value is OFF, while startup level and on-level settings use the previous level.

After successful network startup, a two-second timer requests reports for `onOff` and `currentLevel` through the Zigbee binding table. This synchronizes Zigbee2MQTT with the restored device state without requiring manual attribute reads.

If a report request fails immediately, the firmware retries after five seconds, with a maximum of three attempts including the initial attempt. Successful request submission does not guarantee delivery to the coordinator.

## Validation

The assembled dimmer was installed in its intended location and evaluated from December 11 to December 19, 2026.

| Test | Result |
| --- | --- |
| ON/OFF and brightness control | Passed |
| Brightness retention across power cycles | Passed |
| Default OFF state after power restoration | Passed |
| Startup attribute reporting | Passed |
| Recovery after coordinator shutdown | Passed |
| Recovery after a power outage | Passed |
| Home Assistant state synchronization | Passed |
| Home Assistant light group control | Operational, with noticeable switching delay |
| Extended operational stability | Passed with observations |

No hangs, missed user commands, spontaneous switching, flickering or flashes were reported during the observation period. Independent monitoring of MCU resets was not performed.

An approximately 47-minute device availability interruption was recorded on December 12, coinciding with errors affecting another Zigbee device. An infrastructure-related cause is suspected but has not been confirmed.

Following a power outage on December 18, Zigbee2MQTT recovered automatically after temporary MQTT hostname resolution failures. The dimmer resumed operation without manual re-pairing.

Preliminary thermal checks were performed on an approximately one-meter test strip at 100% and 50% brightness for 20 minutes each. The regulator was slightly warm and the MOSFET remained cool by subjective observation. The installed strip is shorter than the test strip. These checks do not establish maximum load ratings.

## Known limitations

- A perceptible command response delay of approximately 0.5 seconds was observed. Its source has not been established.
- Mixed Zigbee and Tasmota light group operation can produce visibly asynchronous switching.
- An intermediate `currentLevel: 0` report was observed during switching, followed by a report containing the restored brightness. The reporting behavior requires further investigation.
- Native Zigbee group operation with multiple ZH-LD-01 devices has not yet been validated.
- Optional Identify, Effects and alternative power-on behavior modes have not been fully validated.
- Maximum LED strip current and thermal limits have not been established.

## Project status

Version 1.0.0 release candidate. Core dimming functionality has been validated on the assembled device in its intended installation. Extended testing was completed with the observations documented above. No critical firmware defects were confirmed during testing.
