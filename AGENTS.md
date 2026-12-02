# esphome-govee-ble

An ESPHome external component, `govee_ble_light`, that controls Govee lights
over Bluetooth LE from an ESP32. `README.md` describes what it does and the
protocol.

## Layout

- `components/govee_ble_light/`: the component, a light platform on top of
  `ble_client`.
- `example/`: a device configuration for three lights and the package it
  includes for each light. It builds the component from this checkout.

## Checking a change

There are no unit tests. The checks are, from `example/`:

```bash
cp secrets.yaml.example secrets.yaml   # once; fill in dummy values
esphome config govee-ble-example.yaml
esphome compile govee-ble-example.yaml
```

Fix every compiler warning. Behavior can only be tested on a device with a
light.

## Conventions

- Follow the ESPHome conventions: no type annotations in the Python schema
  files, C++ with 2-space indentation, and protected and private members
  suffixed with `_`.
- In `ESP_LOG*` format strings, print `uint32_t` with `PRIu32` from
  `<cinttypes>`, because it is `long unsigned int` on the ESP32 toolchains.
- Keep `README.md` in step with the behavior and the options.
- Commit messages follow Conventional Commits and explain why.
