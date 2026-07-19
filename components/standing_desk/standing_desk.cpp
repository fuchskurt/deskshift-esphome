#include "standing_desk.h"

#include <cmath>

#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

namespace esphome {
namespace standing_desk {

static const char *const TAG = "standing_desk";

static const uint8_t TX_HEADER = 0xF1;
static const uint8_t RX_HEADER = 0xF2;
static const uint8_t FRAME_FOOTER = 0x7E;
static const size_t FRAME_OVERHEAD = 6;  // 2 header bytes + cmd + len + checksum + footer
static const size_t MAX_FRAME_SIZE = 32;

// Commands sent to the desk. All except set height carry no payload.
static const uint8_t CMD_NUDGE_UP = 0x01;
static const uint8_t CMD_NUDGE_DOWN = 0x02;
static const uint8_t CMD_GET_HEIGHT = 0x07;  // also makes the desk report the presets
static const uint8_t CMD_GET_PHYSICAL_LIMITS = 0x0C;
static const uint8_t CMD_SET_HEIGHT = 0x1B;  // payload: height in mm, big-endian
static const uint8_t CMD_STOP = 0x2B;        // doubles as the wake-up command
static const uint8_t CMD_SAVE_PRESET[4] = {0x03, 0x04, 0x25, 0x26};
static const uint8_t CMD_RECALL_PRESET[4] = {0x05, 0x06, 0x27, 0x28};

// Frames received from the desk.
static const uint8_t RX_CMD_HEIGHT = 0x01;
static const uint8_t RX_CMD_PHYSICAL_LIMITS = 0x07;
static const uint8_t RX_CMD_PRESET_FIRST = 0x25;  // 0x25-0x28 = M1-M4

// Send a wake-up first when the desk has been quiet for this long.
static const uint32_t WAKE_AFTER_IDLE_MS = 4000;
// How long a sleeping desk needs after the wake-up before the real command.
static const uint32_t WAKE_SETTLE_MS = 100;
// Publish Idle when no height change has been reported for this long.
static const uint32_t STATUS_IDLE_TIMEOUT_MS = 1000;

// Delay between the boot-time height request and the physical limits request
static const uint32_t BOOT_LIMITS_DELAY_MS = 500;

void StandingDesk::setup() {
  this->publish_status_("Initialising");
  this->request_height();
  // Read the desk's physical limits shortly after boot; the reply is applied
  // to the configured min/max height numbers
  this->set_timeout("boot_limits", BOOT_LIMITS_DELAY_MS, [this]() { this->request_physical_limits(); });
}

void StandingDesk::loop() {
  uint8_t byte;
  while (this->available()) {
    if (!this->read_byte(&byte))
      break;

    if (this->buffer_.empty()) {
      if (byte == RX_HEADER)
        this->buffer_.push_back(byte);
      continue;
    }

    if (this->buffer_.size() == 1) {
      if (byte == RX_HEADER)
        this->buffer_.push_back(byte);
      else
        this->buffer_.clear();
      continue;
    }

    this->buffer_.push_back(byte);

    if (this->buffer_.size() < 4)
      continue;

    const size_t expected = FRAME_OVERHEAD + this->buffer_[3];
    if (expected > MAX_FRAME_SIZE) {
      ESP_LOGW(TAG, "Implausible frame length %u, resyncing", this->buffer_[3]);
      this->buffer_.clear();
      continue;
    }

    if (this->buffer_.size() == expected) {
      this->handle_frame_();
      this->buffer_.clear();
    }
  }
}

void StandingDesk::handle_frame_() {
  const std::vector<uint8_t> &frame = this->buffer_;
  const uint8_t cmd = frame[2];
  const uint8_t len = frame[3];

  if (frame.back() != FRAME_FOOTER) {
    ESP_LOGW(TAG, "Frame for command 0x%02X missing footer, dropping", cmd);
    return;
  }

  uint8_t checksum = 0;
  for (size_t i = 2; i < frame.size() - 2; i++)
    checksum += frame[i];
  if (checksum != frame[frame.size() - 2]) {
    ESP_LOGW(TAG, "Checksum mismatch for command 0x%02X (got 0x%02X, expected 0x%02X)", cmd,
             frame[frame.size() - 2], checksum);
    return;
  }

  // Any valid frame means the desk controller is awake right now
  this->last_rx_ms_ = millis();

  switch (cmd) {
    case RX_CMD_HEIGHT: {
      if (len < 2)
        return;
      const float height = ((frame[4] << 8) | frame[5]) / 10.0f;  // in cm
      this->handle_height_(height);
      break;
    }

    case RX_CMD_PRESET_FIRST:
    case RX_CMD_PRESET_FIRST + 1:
    case RX_CMD_PRESET_FIRST + 2:
    case RX_CMD_PRESET_FIRST + 3: {  // Preset heights M1-M4
      if (len < 2)
        return;
      const float height = ((frame[4] << 8) | frame[5]) / 10.0f;  // in cm
      sensor::Sensor *sens = this->preset_sensors_[cmd - RX_CMD_PRESET_FIRST];
      if (sens != nullptr)
        sens->publish_state(height);
      break;
    }

    case RX_CMD_PHYSICAL_LIMITS: {  // e.g. F2 F2 07 04 04 EF 02 6C 6C 7E
      if (len < 4)
        return;
      const float max_height = ((frame[4] << 8) | frame[5]) / 10.0f;
      const float min_height = ((frame[6] << 8) | frame[7]) / 10.0f;
      ESP_LOGI(TAG, "Desk physical height limits: min %.1f cm, max %.1f cm", min_height, max_height);
      this->apply_limit_(this->min_height_number_, min_height, "min");
      this->apply_limit_(this->max_height_number_, max_height, "max");
      break;
    }

    default:
      ESP_LOGD(TAG, "Unhandled frame, command 0x%02X length %u", cmd, len);
      break;
  }
}

void StandingDesk::handle_height_(float height) {
  if (this->height_number_ != nullptr)
    this->height_number_->publish_state(height);

  if (this->status_sensor_ == nullptr)
    return;

  if (!this->has_last_height_) {
    this->has_last_height_ = true;
    this->last_height_ = height;
    this->publish_status_("Idle");
    return;
  }

  const float delta = height - this->last_height_;
  this->last_height_ = height;

  if (delta > 0.01f) {
    this->publish_status_("Raising");
  } else if (delta < -0.01f) {
    this->publish_status_("Lowering");
  } else {
    this->publish_status_("Idle");
    return;
  }

  // The desk does not always send a final "same height" frame after it stops,
  // so fall back to Idle when the height stops changing.
  this->set_timeout("status_idle", STATUS_IDLE_TIMEOUT_MS, [this]() { this->publish_status_("Idle"); });
}

void StandingDesk::publish_status_(const char *status) {
  // Only publish on change so Home Assistant is not spammed
  if (this->status_sensor_ == nullptr || this->last_status_ == status)
    return;
  this->last_status_ = status;
  this->status_sensor_->publish_state(status);
}

void StandingDesk::nudge_up() { this->send_command_(CMD_NUDGE_UP); }
void StandingDesk::nudge_down() { this->send_command_(CMD_NUDGE_DOWN); }
void StandingDesk::stop() { this->send_command_(CMD_STOP); }
void StandingDesk::request_height() { this->send_command_(CMD_GET_HEIGHT); }
void StandingDesk::request_physical_limits() { this->send_command_(CMD_GET_PHYSICAL_LIMITS); }

void StandingDesk::recall_preset(uint8_t preset) {
  if (preset < 1 || preset > 4) {
    ESP_LOGW(TAG, "Invalid preset %u", preset);
    return;
  }
  this->send_command_(CMD_RECALL_PRESET[preset - 1]);
}

void StandingDesk::save_preset(uint8_t preset) {
  if (preset < 1 || preset > 4) {
    ESP_LOGW(TAG, "Invalid preset %u", preset);
    return;
  }
  this->send_command_(CMD_SAVE_PRESET[preset - 1]);

  // Mirror the current height into the preset sensor right away instead of
  // waiting for the desk to report it back
  sensor::Sensor *sens = this->preset_sensors_[preset - 1];
  if (sens != nullptr && this->height_number_ != nullptr && this->height_number_->has_state())
    sens->publish_state(this->height_number_->state);
}

void StandingDesk::set_height(float height_cm) {
  int height_mm = static_cast<int>(height_cm * 10);  // cm -> mm

  // Compensate desks that consistently stop slightly short of the requested
  // height (offsets are in mm); needs the current height to know the direction
  if (this->height_number_ != nullptr && this->height_number_->has_state() &&
      !std::isnan(this->height_number_->state)) {
    const float current_cm = this->height_number_->state;
    if (height_cm > current_cm)
      height_mm += offset_mm_(this->offset_up_number_);
    else if (height_cm < current_cm)
      height_mm -= offset_mm_(this->offset_down_number_);
  }

  ESP_LOGD(TAG, "Moving desk to %.1f cm (sending %d mm)", height_cm, height_mm);
  this->transmit_frame_(CMD_SET_HEIGHT, {static_cast<uint8_t>(height_mm / 256), static_cast<uint8_t>(height_mm % 256)});
}

void StandingDesk::apply_limit_(number::Number *num, float value, const char *which) {
  if (num == nullptr)
    return;

  // The number's own min/max (from the substitutions) bound what we accept
  const float lo = num->traits.get_min_value();
  const float hi = num->traits.get_max_value();
  const float clamped = clamp(value, lo, hi);
  if (clamped != value) {
    ESP_LOGW(TAG, "Desk %s limit %.1f cm outside the configured %.2f-%.2f cm range, using %.1f cm", which, value, lo,
             hi, clamped);
  }

  if (num->has_state() && std::fabs(num->state - clamped) < 0.001f)
    return;  // already set, don't rewrite flash

  auto call = num->make_call();
  call.set_value(clamped);
  call.perform();
}

int StandingDesk::offset_mm_(number::Number *offset) {
  if (offset == nullptr || !offset->has_state() || std::isnan(offset->state))
    return 0;
  return static_cast<int>(offset->state);
}

void StandingDesk::send_command_(uint8_t cmd) { this->transmit_frame_(cmd, {}); }

void StandingDesk::transmit_frame_(uint8_t cmd, std::vector<uint8_t> payload) {
  std::vector<uint8_t> frame;
  frame.reserve(payload.size() + FRAME_OVERHEAD);
  frame.push_back(TX_HEADER);
  frame.push_back(TX_HEADER);
  frame.push_back(cmd);
  frame.push_back(static_cast<uint8_t>(payload.size()));
  uint8_t checksum = cmd + static_cast<uint8_t>(payload.size());
  for (uint8_t b : payload) {
    frame.push_back(b);
    checksum += b;
  }
  frame.push_back(checksum);
  frame.push_back(FRAME_FOOTER);

  // A controller that has been quiet for a while is assumed to be asleep and
  // would swallow the command, so wake it with a stop command first and send
  // the real command shortly after. A stop command is its own wake-up.
  const uint32_t now = millis();
  if (cmd != CMD_STOP && now - this->last_rx_ms_ >= WAKE_AFTER_IDLE_MS) {
    ESP_LOGD(TAG, "Desk idle, sending wake-up before command 0x%02X", cmd);
    this->write_array({TX_HEADER, TX_HEADER, CMD_STOP, 0x00, CMD_STOP, FRAME_FOOTER});
    this->last_rx_ms_ = now;  // don't wake again for back-to-back commands
    this->set_timeout("tx", WAKE_SETTLE_MS, [this, frame]() { this->write_array(frame); });
    return;
  }

  this->write_array(frame);
}

}  // namespace standing_desk
}  // namespace esphome
