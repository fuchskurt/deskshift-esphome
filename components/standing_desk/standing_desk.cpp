#include "standing_desk.h"

#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

namespace esphome::standing_desk {

static const char *const TAG = "standing_desk";

static const uint8_t TX_HEADER = 0xF1;
static const uint8_t RX_HEADER = 0xF2;
static const uint8_t FRAME_FOOTER = 0x7E;
static const size_t FRAME_OVERHEAD = 6;  // 2 header bytes + CMD + LEN + CHECKSUM + footer
static const size_t MAX_FRAME_SIZE = 32;

// ESP -> desk
static const uint8_t CMD_NUDGE_UP = 0x01;
static const uint8_t CMD_NUDGE_DOWN = 0x02;
static const uint8_t CMD_GET_HEIGHT = 0x07;  // the desk also reports the presets
static const uint8_t CMD_GET_PHYSICAL_LIMITS = 0x0C;
static const uint8_t CMD_SET_HEIGHT = 0x1B;  // payload: height in mm, big-endian
static const uint8_t CMD_STOP = 0x2B;        // also wakes the controller
static const uint8_t CMD_SAVE_PRESET[NUM_PRESETS] = {0x03, 0x04, 0x25, 0x26};
static const uint8_t CMD_RECALL_PRESET[NUM_PRESETS] = {0x05, 0x06, 0x27, 0x28};

// Desk -> ESP
static const uint8_t RX_CMD_HEIGHT = 0x01;           // payload: height in mm
static const uint8_t RX_CMD_PHYSICAL_LIMITS = 0x07;  // payload: max mm, min mm
static const uint8_t RX_CMD_PRESET_M1 = 0x25;        // 0x25-0x28 = M1-M4, payload: height in mm

// A controller that sent nothing for this long is asleep and swallows the
// first command, so a stop command is sent first to wake it.
static const uint32_t WAKE_AFTER_IDLE_MS = 4000;
static const uint32_t WAKE_SETTLE_MS = 100;
// The desk does not always report a final unchanged height after stopping.
static const uint32_t STATUS_IDLE_TIMEOUT_MS = 1000;
static const uint32_t BOOT_LIMITS_DELAY_MS = 500;

static float decode_cm(const uint8_t *data) { return encode_uint16(data[0], data[1]) / 10.0f; }

static bool valid_preset(uint8_t preset) {
  if (preset >= 1 && preset <= NUM_PRESETS)
    return true;
  ESP_LOGW(TAG, "Invalid preset %u", preset);
  return false;
}

static int offset_mm(number::Number *offset) {
  if (offset == nullptr || !offset->has_state() || std::isnan(offset->state))
    return 0;
  return static_cast<int>(lroundf(offset->state));
}

void StandingDesk::setup() {
  this->publish_status_("Initialising");
  this->request_height();
  this->set_timeout("boot_limits", BOOT_LIMITS_DELAY_MS, [this]() { this->request_physical_limits(); });
}

void StandingDesk::dump_config() {
  ESP_LOGCONFIG(TAG, "Standing desk:");
  LOG_TEXT_SENSOR("  ", "Status", this->status_sensor_);
  LOG_SENSOR("  ", "Preset M1", this->preset_sensors_[0]);
  LOG_SENSOR("  ", "Preset M2", this->preset_sensors_[1]);
  LOG_SENSOR("  ", "Preset M3", this->preset_sensors_[2]);
  LOG_SENSOR("  ", "Preset M4", this->preset_sensors_[3]);
}

void StandingDesk::loop() {
  uint8_t byte;
  while (this->available() && this->read_byte(&byte)) {
    // Sync on the two header bytes.
    if (this->rx_buffer_.size() < 2) {
      if (byte == RX_HEADER) {
        this->rx_buffer_.push_back(byte);
      } else {
        this->rx_buffer_.clear();
      }
      continue;
    }

    this->rx_buffer_.push_back(byte);
    if (this->rx_buffer_.size() < 4)
      continue;

    const size_t expected = FRAME_OVERHEAD + this->rx_buffer_[3];
    if (expected > MAX_FRAME_SIZE) {
      ESP_LOGW(TAG, "Implausible frame length %u, resyncing", this->rx_buffer_[3]);
      this->rx_buffer_.clear();
    } else if (this->rx_buffer_.size() == expected) {
      this->handle_frame_();
      this->rx_buffer_.clear();
    }
  }
}

void StandingDesk::handle_frame_() {
  const auto &frame = this->rx_buffer_;
  const uint8_t cmd = frame[2];
  const uint8_t len = frame[3];
  const uint8_t *payload = &frame[4];

  if (frame.back() != FRAME_FOOTER) {
    ESP_LOGW(TAG, "Frame 0x%02X missing footer, dropping", cmd);
    return;
  }

  uint8_t checksum = 0;
  for (size_t i = 2; i < frame.size() - 2; i++)
    checksum += frame[i];
  const uint8_t received = frame[frame.size() - 2];
  if (checksum != received) {
    ESP_LOGW(TAG, "Frame 0x%02X checksum mismatch (got 0x%02X, expected 0x%02X)", cmd, received, checksum);
    return;
  }

  this->last_rx_ms_ = millis();

  if (cmd == RX_CMD_HEIGHT && len >= 2) {
    this->handle_height_(decode_cm(payload));
  } else if (cmd >= RX_CMD_PRESET_M1 && cmd < RX_CMD_PRESET_M1 + NUM_PRESETS && len >= 2) {
    sensor::Sensor *sens = this->preset_sensors_[cmd - RX_CMD_PRESET_M1];
    if (sens != nullptr)
      sens->publish_state(decode_cm(payload));
  } else if (cmd == RX_CMD_PHYSICAL_LIMITS && len >= 4) {
    const float max_cm = decode_cm(payload);
    const float min_cm = decode_cm(payload + 2);
    ESP_LOGI(TAG, "Physical height limits: %.1f-%.1f cm", min_cm, max_cm);
    this->apply_limit_(this->min_height_number_, min_cm, "min");
    this->apply_limit_(this->max_height_number_, max_cm, "max");
  } else {
    ESP_LOGD(TAG, "Unhandled frame 0x%02X, length %u", cmd, len);
  }
}

void StandingDesk::handle_height_(float height_cm) {
  if (this->height_number_ != nullptr)
    this->height_number_->publish_state(height_cm);

  const float delta = std::isnan(this->last_height_) ? 0.0f : height_cm - this->last_height_;
  this->last_height_ = height_cm;

  if (delta > 0.01f) {
    this->publish_status_("Raising");
  } else if (delta < -0.01f) {
    this->publish_status_("Lowering");
  } else {
    this->publish_status_("Idle");
    return;
  }
  this->set_timeout("status_idle", STATUS_IDLE_TIMEOUT_MS, [this]() { this->publish_status_("Idle"); });
}

void StandingDesk::publish_status_(const char *status) {
  // All statuses are string literals, so pointer comparison detects changes.
  if (this->status_sensor_ == nullptr || this->last_status_ == status)
    return;
  this->last_status_ = status;
  this->status_sensor_->publish_state(status);
}

void StandingDesk::nudge_up() { this->send_frame_(CMD_NUDGE_UP); }
void StandingDesk::nudge_down() { this->send_frame_(CMD_NUDGE_DOWN); }
void StandingDesk::stop() { this->send_frame_(CMD_STOP); }
void StandingDesk::request_height() { this->send_frame_(CMD_GET_HEIGHT); }
void StandingDesk::request_physical_limits() { this->send_frame_(CMD_GET_PHYSICAL_LIMITS); }

void StandingDesk::recall_preset(uint8_t preset) {
  if (valid_preset(preset))
    this->send_frame_(CMD_RECALL_PRESET[preset - 1]);
}

void StandingDesk::save_preset(uint8_t preset) {
  if (!valid_preset(preset))
    return;
  this->send_frame_(CMD_SAVE_PRESET[preset - 1]);

  // The desk does not report the new preset height on its own.
  sensor::Sensor *sens = this->preset_sensors_[preset - 1];
  if (sens != nullptr && this->height_number_ != nullptr && this->height_number_->has_state())
    sens->publish_state(this->height_number_->state);
}

void StandingDesk::set_height(float height_cm) {
  int height_mm = static_cast<int>(lroundf(height_cm * 10.0f));

  // Some desks consistently stop short of the target; the offsets compensate
  // depending on the direction of travel.
  if (this->height_number_ != nullptr && this->height_number_->has_state() &&
      !std::isnan(this->height_number_->state)) {
    const float current_cm = this->height_number_->state;
    if (height_cm > current_cm) {
      height_mm += offset_mm(this->offset_up_number_);
    } else if (height_cm < current_cm) {
      height_mm -= offset_mm(this->offset_down_number_);
    }
  }
  const uint16_t target_mm = clamp(height_mm, 0, 0xFFFF);

  ESP_LOGD(TAG, "Moving to %.1f cm (sending %u mm)", height_cm, target_mm);
  this->send_frame_(CMD_SET_HEIGHT, {static_cast<uint8_t>(target_mm >> 8), static_cast<uint8_t>(target_mm & 0xFF)});
}

void StandingDesk::apply_limit_(number::Number *num, float value_cm, const char *which) {
  if (num == nullptr)
    return;

  const float lo = num->traits.get_min_value();
  const float hi = num->traits.get_max_value();
  const float clamped = clamp(value_cm, lo, hi);
  if (clamped != value_cm) {
    ESP_LOGW(TAG, "Desk %s limit %.1f cm outside configured range %.1f-%.1f cm, using %.1f cm", which, value_cm, lo,
             hi, clamped);
  }

  if (num->has_state() && std::fabs(num->state - clamped) < 0.001f)
    return;  // avoid needless flash writes

  auto call = num->make_call();
  call.set_value(clamped);
  call.perform();
}

void StandingDesk::send_frame_(uint8_t cmd, const std::vector<uint8_t> &payload) {
  std::vector<uint8_t> frame{TX_HEADER, TX_HEADER, cmd, static_cast<uint8_t>(payload.size())};
  frame.insert(frame.end(), payload.begin(), payload.end());
  uint8_t checksum = 0;
  for (size_t i = 2; i < frame.size(); i++)
    checksum += frame[i];
  frame.push_back(checksum);
  frame.push_back(FRAME_FOOTER);

  if (cmd == CMD_STOP) {
    // Stop wakes the controller by itself and must not be followed by a
    // movement command that was still waiting for the wake-up.
    this->cancel_timeout("wake");
    this->pending_tx_.clear();
    this->write_array(frame);
    return;
  }

  if (!this->pending_tx_.empty()) {
    this->pending_tx_.push_back(std::move(frame));  // wake-up in progress, keep order
    return;
  }

  const uint32_t now = millis();
  if (now - this->last_rx_ms_ < WAKE_AFTER_IDLE_MS) {
    this->write_array(frame);
    return;
  }

  ESP_LOGD(TAG, "Desk idle, waking it before command 0x%02X", cmd);
  this->send_frame_(CMD_STOP);
  this->last_rx_ms_ = now;
  this->pending_tx_.push_back(std::move(frame));
  this->set_timeout("wake", WAKE_SETTLE_MS, [this]() { this->flush_pending_(); });
}

void StandingDesk::flush_pending_() {
  for (const auto &frame : this->pending_tx_)
    this->write_array(frame);
  this->pending_tx_.clear();
}

}  // namespace esphome::standing_desk
