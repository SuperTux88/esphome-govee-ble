#include "govee_ble_light.h"

#ifdef USE_ESP32

#include <algorithm>
#include <cmath>

#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

namespace esphome::govee_ble_light {

static const char *const TAG = "govee_ble_light";

static const char *const SERVICE_UUID = "00010203-0405-0607-0809-0a0b0c0d1910";
static const char *const WRITE_UUID = "00010203-0405-0607-0809-0a0b0c0d2b11";
static const char *const NOTIFY_UUID = "00010203-0405-0607-0809-0a0b0c0d2b10";

// The Govee app sends it every 2 s. The light drops the connection after
// about 10 s without it.
static const uint32_t KEEP_ALIVE_INTERVAL_MS = 2000;

static const uint8_t CMD_WRITE = 0x33;
static const uint8_t CMD_READ = 0xAA;
static const uint8_t ATTR_POWER = 0x01;
static const uint8_t ATTR_BRIGHTNESS = 0x04;
static const uint8_t ATTR_COLOR = 0x05;
static const uint8_t COLOR_MODE_MANUAL = 0x0D;

void GoveeBleLight::setup() {
  this->set_interval("keep_alive", KEEP_ALIVE_INTERVAL_MS, [this]() {
    if (this->ready_())
      this->send_(make_frame_({CMD_READ, ATTR_POWER}));
  });
}

void GoveeBleLight::dump_config() {
  ESP_LOGCONFIG(TAG, "Govee BLE light:\n  MAC address: %s", this->parent()->address_str());
}

light::LightTraits GoveeBleLight::get_traits() {
  light::LightTraits traits;
  traits.set_supported_color_modes({light::ColorMode::RGB, light::ColorMode::COLOR_TEMPERATURE});
  traits.set_min_mireds(this->cold_white_temperature_);
  traits.set_max_mireds(this->warm_white_temperature_);
  return traits;
}

void GoveeBleLight::write_state(light::LightState *state) {
  const LampState target = to_lamp_state_(state->current_values);
  if (!this->ready_()) {
    ESP_LOGW(TAG, "[%s] Not connected, cannot switch %s", this->parent()->address_str(), target.on ? "on" : "off");
    return;
  }
  // Sent back to back, power, brightness and color all take effect, and the
  // light comes on at once at the new brightness and color. Over Matter it
  // comes on at the old values first.
  const bool turning_on = target.on && !(this->sent_.has_value() && this->sent_->on);
  if (turning_on)
    this->send_(make_frame_({CMD_WRITE, ATTR_POWER, 1}));
  if (target.on) {
    if (turning_on || target.brightness != this->sent_->brightness)
      this->send_(make_frame_({CMD_WRITE, ATTR_BRIGHTNESS, target.brightness}));
    if (turning_on || !target.same_color(*this->sent_)) {
      if (target.rgb) {
        this->send_(make_frame_({CMD_WRITE, ATTR_COLOR, COLOR_MODE_MANUAL, target.red, target.green, target.blue}));
      } else {
        this->send_(make_frame_({CMD_WRITE, ATTR_COLOR, COLOR_MODE_MANUAL, 0, 0, 0,
                                 static_cast<uint8_t>(target.kelvin >> 8), static_cast<uint8_t>(target.kelvin)}));
      }
    }
    this->sent_ = target;
  } else if (!this->sent_.has_value() || this->sent_->on) {
    this->send_(make_frame_({CMD_WRITE, ATTR_POWER, 0}));
    LampState off = this->sent_.value_or(target);
    off.on = false;
    this->sent_ = off;
  }
}

GoveeBleLight::LampState GoveeBleLight::to_lamp_state_(const light::LightColorValues &values) {
  LampState lamp;
  lamp.on = values.is_on();
  // A dimmed light that is on never becomes 0 %.
  lamp.brightness = static_cast<uint8_t>(std::clamp(std::lround(values.get_brightness() * 100.0f), 1L, 100L));
  lamp.rgb = values.get_color_mode() == light::ColorMode::RGB;
  lamp.red = static_cast<uint8_t>(std::lround(values.get_red() * 255.0f));
  lamp.green = static_cast<uint8_t>(std::lround(values.get_green() * 255.0f));
  lamp.blue = static_cast<uint8_t>(std::lround(values.get_blue() * 255.0f));
  lamp.kelvin = static_cast<uint16_t>(std::lround(values.get_color_temperature_kelvin()));
  return lamp;
}

void GoveeBleLight::gattc_event_handler(esp_gattc_cb_event_t event, esp_gatt_if_t gattc_if,
                                        esp_ble_gattc_cb_param_t *param) {
  switch (event) {
    case ESP_GATTC_SEARCH_CMPL_EVT: {
      auto service = espbt::ESPBTUUID::from_raw(SERVICE_UUID);
      auto *write_chr = this->parent()->get_characteristic(service, espbt::ESPBTUUID::from_raw(WRITE_UUID));
      auto *notify_chr = this->parent()->get_characteristic(service, espbt::ESPBTUUID::from_raw(NOTIFY_UUID));
      if (write_chr == nullptr || notify_chr == nullptr) {
        ESP_LOGE(TAG, "[%s] Govee characteristics not found", this->parent()->address_str());
        break;
      }
      // The parent frees the GATT cache once this node is established, so keep
      // the handles, not the characteristics.
      this->write_handle_ = write_chr->handle;
      this->notify_handle_ = notify_chr->handle;
      auto status = this->parent()->register_for_notify(this->notify_handle_);
      if (status != ESP_OK)
        ESP_LOGW(TAG, "[%s] register_for_notify failed, status=%d", this->parent()->address_str(), status);
      break;
    }
    case ESP_GATTC_REG_FOR_NOTIFY_EVT: {
      if (param->reg_for_notify.handle != this->notify_handle_)
        break;
      if (param->reg_for_notify.status != ESP_GATT_OK) {
        ESP_LOGW(TAG, "[%s] Registering for notifications failed, status=%d", this->parent()->address_str(),
                 param->reg_for_notify.status);
        break;
      }
      this->node_state = espbt::ClientState::ESTABLISHED;
      this->sent_.reset();
      ESP_LOGI(TAG, "[%s] Ready", this->parent()->address_str());
      break;
    }
    case ESP_GATTC_NOTIFY_EVT: {
      if (param->notify.handle != this->notify_handle_)
        break;
      char hex[format_hex_pretty_size(20)];
      format_hex_pretty_to(hex, param->notify.value, std::min<size_t>(param->notify.value_len, 20), ' ');
      // The keep-alive replies arrive every 2 s; everything else is of interest.
      if (param->notify.value_len >= 2 && param->notify.value[0] == CMD_READ && param->notify.value[1] == ATTR_POWER) {
        ESP_LOGV(TAG, "[%s] <- %s", this->parent()->address_str(), hex);
      } else {
        ESP_LOGD(TAG, "[%s] <- %s", this->parent()->address_str(), hex);
      }
      break;
    }
    case ESP_GATTC_CLOSE_EVT:
    case ESP_GATTC_DISCONNECT_EVT: {
      this->node_state = espbt::ClientState::IDLE;
      this->write_handle_ = 0;
      this->notify_handle_ = 0;
      break;
    }
    default:
      break;
  }
}

GoveeBleLight::Frame GoveeBleLight::make_frame_(std::initializer_list<uint8_t> payload) {
  Frame frame{};
  size_t i = 0;
  for (uint8_t byte : payload) {
    if (i >= frame.size() - 1)
      break;
    frame[i++] = byte;
  }
  uint8_t checksum = 0;
  for (size_t j = 0; j < frame.size() - 1; j++)
    checksum ^= frame[j];
  frame[frame.size() - 1] = checksum;
  return frame;
}

void GoveeBleLight::send_(const Frame &frame) {
  char hex[format_hex_pretty_size(20)];
  format_hex_pretty_to(hex, frame.data(), frame.size(), ' ');
  if (frame[0] == CMD_READ && frame[1] == ATTR_POWER) {
    ESP_LOGV(TAG, "[%s] -> %s", this->parent()->address_str(), hex);
  } else {
    ESP_LOGD(TAG, "[%s] -> %s", this->parent()->address_str(), hex);
  }
  // The light offers write without response, and acknowledges each command
  // with a notification instead.
  auto err = esp_ble_gattc_write_char(this->parent()->get_gattc_if(), this->parent()->get_conn_id(),
                                      this->write_handle_, frame.size(), const_cast<uint8_t *>(frame.data()),
                                      ESP_GATT_WRITE_TYPE_NO_RSP, ESP_GATT_AUTH_REQ_NONE);
  if (err != ESP_OK)
    ESP_LOGW(TAG, "[%s] Write failed, err=%d", this->parent()->address_str(), err);
}

}  // namespace esphome::govee_ble_light

#endif  // USE_ESP32
