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
/// sends the keep-alive the Govee app sends. It reads the light's state after
/// every connect and polls it with every keep-alive, so changes made
/// elsewhere, such as over Matter, show up, and publishes it without sending
/// it back.
class GoveeBleLight : public Component, public light::LightOutput, public ble_client::BLEClientNode {
 public:
  void setup() override;
  void dump_config() override;

  void set_cold_white_temperature(float mireds) { this->cold_white_temperature_ = mireds; }
  void set_warm_white_temperature(float mireds) { this->warm_white_temperature_ = mireds; }

  light::LightTraits get_traits() override;
  void setup_state(light::LightState *state) override { this->state_ = state; }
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
    /// Brightness and color of a light that is off do not matter, because
    /// turning it on sends them again.
    bool same_visible(const LampState &other) const {
      return this->on == other.on && (!this->on || (this->brightness == other.brightness && this->same_color(other)));
    }
  };

  /// The parts of LampState that are known, as bits.
  enum Part : uint8_t {
    PART_POWER = 1 << 0,
    PART_BRIGHTNESS = 1 << 1,
    PART_COLOR = 1 << 2,
    PART_ALL = PART_POWER | PART_BRIGHTNESS | PART_COLOR,
  };

  static LampState to_lamp_state_(const light::LightColorValues &values);
  void on_notify_(const uint8_t *data, uint16_t length);
  void request_state_();
  void publish_();
  void publish_off_();
  /// Pads the payload to 19 bytes and appends the XOR checksum.
  static Frame make_frame_(std::initializer_list<uint8_t> payload);
  void send_(const Frame &frame);
  bool ready_() { return this->node_state == espbt::ClientState::ESTABLISHED; }

  light::LightState *state_{nullptr};
  float cold_white_temperature_{0};
  float warm_white_temperature_{0};
  uint16_t write_handle_{0};
  uint16_t notify_handle_{0};
  /// The light's state, from what it reported and what it was told since.
  LampState lamp_;
  /// Which parts of lamp_ are known; none after every connect.
  uint8_t known_{0};
  bool published_{false};
  bool poll_color_next_{false};
  uint32_t last_write_ms_{0};
};

}  // namespace esphome::govee_ble_light

#endif  // USE_ESP32
