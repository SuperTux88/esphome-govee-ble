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
// The light reports changes made elsewhere, such as over Matter, with this.
static const uint8_t CMD_CHANGED = 0xEE;

// A reply that arrives this soon after a write may still describe the state
// from before it: a keep-alive sent just before an off command can be
// answered with "on" after it.
static const uint32_t STALE_REPLY_MS = 1000;

void GoveeBleLight::setup() {
  this->set_interval("keep_alive", KEEP_ALIVE_INTERVAL_MS, [this]() {
    if (!this->ready_())
      return;
    this->send_(make_frame_({CMD_READ, ATTR_POWER}));
    // A color change over Matter sends no EE notification, so brightness and
    // color are polled in turn.
    this->send_(make_frame_({CMD_READ, this->poll_color_next_ ? ATTR_COLOR : ATTR_BRIGHTNESS}));
    this->poll_color_next_ = !this->poll_color_next_;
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
    if (target.on) {
      ESP_LOGW(TAG, "[%s] Not connected, cannot switch on", this->parent()->address_str());
      // Not from within write_state(), whose caller is still busy with this
      // state.
      this->defer("publish_off", [this]() { this->publish_off_(); });
    }
    return;
  }
  // Sent back to back, power, brightness and color all take effect, and the
  // light comes on at once at the new brightness and color. Over Matter it
  // comes on at the old values first.
  const bool turning_on = target.on && !((this->known_ & PART_POWER) && this->lamp_.on);
  if (turning_on)
    this->send_(make_frame_({CMD_WRITE, ATTR_POWER, 1}));
  if (target.on) {
    if (turning_on || !(this->known_ & PART_BRIGHTNESS) || target.brightness != this->lamp_.brightness)
      this->send_(make_frame_({CMD_WRITE, ATTR_BRIGHTNESS, target.brightness}));
    if (turning_on || !(this->known_ & PART_COLOR) || !target.same_color(this->lamp_)) {
      if (target.rgb) {
        this->send_(make_frame_({CMD_WRITE, ATTR_COLOR, COLOR_MODE_MANUAL, target.red, target.green, target.blue}));
      } else {
        this->send_(make_frame_({CMD_WRITE, ATTR_COLOR, COLOR_MODE_MANUAL, 0, 0, 0,
                                 static_cast<uint8_t>(target.kelvin >> 8), static_cast<uint8_t>(target.kelvin)}));
      }
    }
    this->lamp_ = target;
    this->known_ = PART_ALL;
  } else if (!(this->known_ & PART_POWER) || this->lamp_.on) {
    this->send_(make_frame_({CMD_WRITE, ATTR_POWER, 0}));
    this->lamp_.on = false;
    this->known_ |= PART_POWER;
  }
}

void GoveeBleLight::request_state_() {
  this->send_(make_frame_({CMD_READ, ATTR_POWER}));
  this->send_(make_frame_({CMD_READ, ATTR_BRIGHTNESS}));
  this->send_(make_frame_({CMD_READ, ATTR_COLOR}));
}

void GoveeBleLight::on_notify_(const uint8_t *data, uint16_t length) {
  if (length < 3)
    return;
  if (data[0] == CMD_CHANGED) {
    this->request_state_();
    return;
  }
  if (data[0] != CMD_READ)
    return;
  if (this->last_write_ms_ != 0 && millis() - this->last_write_ms_ < STALE_REPLY_MS) {
    ESP_LOGV(TAG, "[%s] Ignoring a reply right after a write", this->parent()->address_str());
    return;
  }

  LampState next = this->lamp_;
  switch (data[1]) {
    case ATTR_POWER:
      next.on = data[2] != 0;
      this->known_ |= PART_POWER;
      break;
    case ATTR_BRIGHTNESS:
      next.brightness = data[2];
      this->known_ |= PART_BRIGHTNESS;
      break;
    case ATTR_COLOR:
      if (length < 8)
        return;
      if (data[2] == COLOR_MODE_MANUAL) {
        // White reports a color temperature, and red, green and blue as
        // ff 02 02 whatever the temperature; a color reports 0 K.
        const uint16_t kelvin = (data[6] << 8) | data[7];
        next.rgb = kelvin == 0;
        next.kelvin = kelvin;
        // ESPHome stores a color scaled to a strongest channel of 255.
        // Scaling the report the same way keeps a darker color from counting
        // as a change at every poll.
        const uint8_t strongest = std::max({data[3], data[4], data[5]});
        const float scale = strongest == 0 ? 1.0f : 255.0f / strongest;
        next.red = static_cast<uint8_t>(std::lround(data[3] * scale));
        next.green = static_cast<uint8_t>(std::lround(data[4] * scale));
        next.blue = static_cast<uint8_t>(std::lround(data[5] * scale));
      } else {
        // A scene or music mode set in the Govee app has no color to show.
        ESP_LOGD(TAG, "[%s] Color mode 0x%02X is not supported", this->parent()->address_str(), data[2]);
      }
      this->known_ |= PART_COLOR;
      break;
    default:
      return;
  }

  const bool changed = !next.same_visible(this->lamp_);
  this->lamp_ = next;
  if (this->known_ == PART_ALL && (changed || !this->published_))
    this->publish_();
}

void GoveeBleLight::publish_off_() {
  // ESPHome cannot mark a single light unavailable. A light that drops the
  // connection has mostly lost power, so it is shown off, and a command it
  // cannot receive does not show as done.
  this->lamp_.on = false;
  if (this->state_ == nullptr || !this->state_->current_values.is_on())
    return;
  auto call = this->state_->make_call();
  call.set_state(false);
  call.perform();
}

void GoveeBleLight::publish_() {
  const LampState lamp = this->lamp_;
  ESP_LOGD(TAG, "[%s] Light reports %s, %u %%, %s", this->parent()->address_str(), lamp.on ? "on" : "off",
           lamp.brightness, lamp.rgb ? "color" : "white");
  auto call = this->state_->make_call();
  call.set_state(lamp.on);
  if (lamp.on) {
    call.set_brightness(lamp.brightness / 100.0f);
    if (lamp.rgb) {
      call.set_color_mode(light::ColorMode::RGB);
      call.set_rgb(lamp.red / 255.0f, lamp.green / 255.0f, lamp.blue / 255.0f);
    } else if (lamp.kelvin != 0) {
      call.set_color_mode(light::ColorMode::COLOR_TEMPERATURE);
      call.set_color_temperature(1000000.0f / lamp.kelvin);
    }
  }
  call.perform();
  this->published_ = true;
  // The transition length is 0, so perform() has already set the current
  // values, and the write_state() it schedules compares against them. Taking
  // them over, rounded and normalized as ESPHome stores them, keeps that
  // write from sending anything back to the light.
  LampState current = to_lamp_state_(this->state_->current_values);
  if (lamp.on) {
    this->lamp_ = current;
  } else {
    this->lamp_.on = false;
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
      this->known_ = 0;
      this->published_ = false;
      ESP_LOGI(TAG, "[%s] Ready", this->parent()->address_str());
      this->request_state_();
      break;
    }
    case ESP_GATTC_NOTIFY_EVT: {
      if (param->notify.handle != this->notify_handle_)
        break;
      char hex[format_hex_pretty_size(20)];
      format_hex_pretty_to(hex, param->notify.value, std::min<size_t>(param->notify.value_len, 20), ' ');
      // Replies to the reads arrive every 2 s; everything else is of interest.
      if (param->notify.value_len >= 1 && param->notify.value[0] == CMD_READ) {
        ESP_LOGV(TAG, "[%s] <- %s", this->parent()->address_str(), hex);
      } else {
        ESP_LOGD(TAG, "[%s] <- %s", this->parent()->address_str(), hex);
      }
      this->on_notify_(param->notify.value, param->notify.value_len);
      break;
    }
    case ESP_GATTC_CLOSE_EVT:
    case ESP_GATTC_DISCONNECT_EVT: {
      this->node_state = espbt::ClientState::IDLE;
      this->write_handle_ = 0;
      this->notify_handle_ = 0;
      this->publish_off_();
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
  if (frame[0] == CMD_READ) {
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
  if (frame[0] == CMD_WRITE)
    this->last_write_ms_ = millis();
}

}  // namespace esphome::govee_ble_light

#endif  // USE_ESP32
