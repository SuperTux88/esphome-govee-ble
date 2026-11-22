#pragma once

#ifdef USE_ESP32

#include <array>
#include <cstdint>
#include <initializer_list>
#include <optional>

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

  void set_cold_white_temperature(float mireds) { this->cold_white_temperature_ = mireds; }
  void set_warm_white_temperature(float mireds) { this->warm_white_temperature_ = mireds; }

  light::LightTraits get_traits() override;
  void write_state(light::LightState *state) override;

  void gattc_event_handler(esp_gattc_cb_event_t event, esp_gatt_if_t gattc_if,
                           esp_ble_gattc_cb_param_t *param) override;

 protected:
  using Frame = std::array<uint8_t, 20>;

  /// The light's values in the units its commands take.
  struct LampState {
    bool on{false};
    uint8_t brightness{0};  // percent
    bool rgb{false};        // otherwise white at a color temperature
    uint8_t red{0};
    uint8_t green{0};
    uint8_t blue{0};
    uint16_t kelvin{0};

    bool same_color(const LampState &other) const {
      return this->rgb == other.rgb &&
             (this->rgb ? this->red == other.red && this->green == other.green && this->blue == other.blue
                        : this->kelvin == other.kelvin);
    }
  };

  static LampState to_lamp_state_(const light::LightColorValues &values);
  /// Pads the payload to 19 bytes and appends the XOR checksum.
  static Frame make_frame_(std::initializer_list<uint8_t> payload);
  void send_(const Frame &frame);
  bool ready_() { return this->node_state == espbt::ClientState::ESTABLISHED; }

  float cold_white_temperature_{0};
  float warm_white_temperature_{0};
  uint16_t write_handle_{0};
  uint16_t notify_handle_{0};
  /// What the light was last told; unknown after every connect.
  std::optional<LampState> sent_;
};

}  // namespace esphome::govee_ble_light

#endif  // USE_ESP32
