# esphome-govee-ble

An [ESPHome](https://esphome.io) external component that controls Govee
lights over Bluetooth LE. The ESP keeps the connection to each light open, so
commands take effect without a connection setup, and Home Assistant gets
ordinary light entities through the ESPHome integration.

Tested with the Govee H600D bulb. Over Matter, the H600D drops parts of
combined commands: turned off bright, it comes back bright before it dims, and
turned off in white, it stays white when switched on in a color. Over
Bluetooth, power, brightness and color sent back to back all arrive.

## Status

- **Light:** Govee H600D. Other Govee lights that use the same protocol may
  work, but are untested.
- **ESP:** ESP32-C3 with the ESP-IDF framework. Arduino is untested.
- **ESPHome:** 2026.11.
- **Long-running test:** One ESP32-C3 held three H600D for over 6 days without
  a reboot and without a single reconnect. Short drops of its Wi-Fi link to
  Home Assistant did not affect the Bluetooth connections.

## Installation

```yaml
external_components:
  - source: github://SuperTux88/esphome-govee-ble@main
    components: [govee_ble_light]

esp32_ble:
  # One per light. ESPHome allows up to 9 and recommends at most 5.
  max_connections: 3

esp32_ble_tracker:

ble_client:
  - mac_address: AA:BB:CC:DD:EE:01
    id: govee_1

light:
  - platform: govee_ble_light
    ble_client_id: govee_1
    name: Light 1
```

[`example/`](example/) has a complete device configuration for three lights,
with a package that adds diagnostics for each connection: whether the light is
connected, how often it connected, and its signal strength.

### On an ESP that does more

When the ESP has a job of its own, such as controlling another device, its lights
show in Home Assistant as entities of that device, in its room and with its name
in front. An ESPHome [sub-device](https://esphome.io/components/esphome/#sub-devices)
per light gives each one a device of its own, with its own room and name:

```yaml
esphome:
  areas:
    - id: living_room
      name: Living Room
  devices:
    - id: light_1_device
      name: Living Room Light 1
      area_id: living_room
      relation: via

light:
  - platform: govee_ble_light
    ble_client_id: govee_1
    device_id: light_1_device
    # Named like its device.
    name: None
```

The diagnostic entities can take the same `device_id`.

### Finding the address

Each light needs its Bluetooth address. A Bluetooth scanner app shows it, as
does the ESPHome log with `esp32_ble_tracker` at the debug level. On the
H600D bulbs tested, it was the Wi-Fi MAC address plus 2.

## Configuration

All options of an ESPHome [light](https://esphome.io/components/light/) apply,
plus:

- **ble_client_id** (**Required**): The `ble_client` that connects to the
  light.
- **default_transition_length** (*Optional*): Defaults to `0s`, because a
  transition would send a command for every step.
- **cold_white_color_temperature** (*Optional*): Defaults to `6500K`.
- **warm_white_color_temperature** (*Optional*): Defaults to `2700K`, which
  with the default above is the range the H600D reports over Matter.

The light has an RGB and a color temperature mode.

## Behavior

- **One connection per light:** While the ESP holds the connection, the Govee
  app shows the light as offline.
- **Reading back:** After every connect, the component reads power,
  brightness and color from the light. With every keep-alive, every 2 s, it
  reads the power state and, in turn, brightness or color, so a change made
  elsewhere, for example over Matter, shows up within about 4 s.
- **Sending:** A change sends only what differs from what the light was last
  told. Brightness goes to the light in percent and never rounds down to 0 %
  while on.
- **Lost connection:** ESPHome cannot mark a single light as unavailable, so
  a light without a connection is shown as off. Mostly it is, having lost
  power. A command to turn it on while it is not connected is reverted to off
  at once. After the next connect, the light's real state is read back.
- **Reconnecting:** After a power loss, the H600D was connected again within
  about 5 s. After the ESP started, the third of three lights was connected
  after about 45 s.
- **Scenes:** A scene or music mode set in the Govee app reports no color the
  light entity can show, so the entity keeps its last color.

## Protocol

As observed on the H600D:

- **Service:** `00010203-0405-0607-0809-0a0b0c0d1910`. Commands go to
  characteristic `…2b11` as writes without response, and the light answers
  with notifications on `…2b10`.
- **Frames:** 20 bytes. The last byte is the XOR of the first 19.
- **Keep-alive:** `AA 01` every 2 s, as the Govee app sends it. The light
  drops a connection after about 10 s without it.
- **Commands:**
  - `33 01 xx` switches off (`00`) or on (`01`).
  - `33 04 xx` sets the brightness in percent.
  - `33 05 0D R G B` sets a color.
  - `33 05 0D 00 00 00 Khi Klo` sets a color temperature in kelvin.

  Each command is acknowledged with `33 xx 00`.
- **Reads:** `AA 01`, `AA 04` and `AA 05` return power, brightness and
  color in the same layout. In white, the color reply carries the color
  temperature, and red, green and blue as `FF 02 02`. In color, it carries
  0 K.
- **Changes made elsewhere:** The light sometimes sends `EE 20 xx` when it
  changed over Matter, which makes the component read everything again. A
  color change sends none, hence the polling.

## Acknowledgements

- [ioiototm/Govee-BLE-Light-Control-2-MQTT](https://github.com/ioiototm/Govee-BLE-Light-Control-2-MQTT)
  showed that a Govee light stays reliably controllable when the connection
  is held open with a keep-alive every 2 s, and provided the command frames.
- [egold555/Govee-Reverse-Engineering](https://github.com/egold555/Govee-Reverse-Engineering)
  documents the Govee Bluetooth protocol, including the read commands.
- [Fefedu973/Universal-Govee-Bluetooth-control](https://github.com/Fefedu973/Universal-Govee-Bluetooth-control)
  is the project Govee-BLE-Light-Control-2-MQTT started from.

## License

[MIT](LICENSE). ESPHome itself is licensed under GPLv3 for its C++ part, so a
firmware built with it falls under GPLv3 as a whole.
