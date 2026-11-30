#pragma once

#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

#include "esphome/components/number/number.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/text_sensor/text_sensor.h"
#include "esphome/components/uart/uart.h"
#include "esphome/core/component.h"

namespace esphome::standing_desk {

static const uint8_t NUM_PRESETS = 4;

// UART driver for desk controllers using this frame format (both directions):
//   F1 F1 CMD LEN <payload> CHECKSUM 7E   (ESP -> desk)
//   F2 F2 CMD LEN <payload> CHECKSUM 7E   (desk -> ESP)
// CHECKSUM is the low byte of CMD + LEN + payload.
class StandingDesk : public Component, public uart::UARTDevice {
 public:
  void set_height_number(number::Number *num) { this->height_number_ = num; }
  void set_status_sensor(text_sensor::TextSensor *sens) { this->status_sensor_ = sens; }
  void set_offset_up_number(number::Number *num) { this->offset_up_number_ = num; }
  void set_offset_down_number(number::Number *num) { this->offset_down_number_ = num; }
  void set_min_height_number(number::Number *num) { this->min_height_number_ = num; }
  void set_max_height_number(number::Number *num) { this->max_height_number_ = num; }
  void set_preset_sensor(uint8_t index, sensor::Sensor *sens) { this->preset_sensors_[index] = sens; }

  void setup() override;
  void loop() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::DATA; }

  void nudge_up();
  void nudge_down();
  void stop();
  void request_height();
  void request_physical_limits();
  // Presets are numbered 1-4 (M1-M4).
  void recall_preset(uint8_t preset);
  void save_preset(uint8_t preset);
  void set_height(float height_cm);

 protected:
  void handle_frame_();
  void handle_height_(float height_cm);
  void publish_status_(const char *status);
  void apply_limit_(number::Number *num, float value_cm, const char *which);
  void send_frame_(uint8_t cmd, const std::vector<uint8_t> &payload = {});
  void flush_pending_();

  number::Number *height_number_{nullptr};
  number::Number *offset_up_number_{nullptr};
  number::Number *offset_down_number_{nullptr};
  number::Number *min_height_number_{nullptr};
  number::Number *max_height_number_{nullptr};
  std::array<sensor::Sensor *, NUM_PRESETS> preset_sensors_{};
  text_sensor::TextSensor *status_sensor_{nullptr};

  std::vector<uint8_t> rx_buffer_;
  // Frames held back until a sleeping controller has woken up.
  std::vector<std::vector<uint8_t>> pending_tx_;
  uint32_t last_rx_ms_{0};
  float last_height_{NAN};
  const char *last_status_{nullptr};
};

}  // namespace esphome::standing_desk
