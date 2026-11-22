#pragma once

#ifdef USE_ESP32

#include <array>
#include <cstdint>
#include <initializer_list>

#include "esphome/components/ble_client/ble_client.h"
#include "esphome/components/light/light_output.h"
#include "esphome/core/component.h"

namespace esphome::govee_ble_light {

namespace espbt = esphome::esp32_ble_tracker;

/// A Govee light that keeps its Bluetooth LE connection open.
///
/// The light drops a connection that stays silent for a few seconds, so this
/// sends the keep-alive the Govee app sends.
class GoveeBleLight : public Component, public light::LightOutput, public ble_client::BLEClientNode {
 public:
  void setup() override;
  void dump_config() override;

  light::LightTraits get_traits() override;
  void write_state(light::LightState *state) override;

  void gattc_event_handler(esp_gattc_cb_event_t event, esp_gatt_if_t gattc_if,
                           esp_ble_gattc_cb_param_t *param) override;

 protected:
  using Frame = std::array<uint8_t, 20>;

  /// Pads the payload to 19 bytes and appends the XOR checksum.
  static Frame make_frame_(std::initializer_list<uint8_t> payload);
  void send_(const Frame &frame);
  bool ready_() { return this->node_state == espbt::ClientState::ESTABLISHED; }

  uint16_t write_handle_{0};
  uint16_t notify_handle_{0};
};

}  // namespace esphome::govee_ble_light

#endif  // USE_ESP32
