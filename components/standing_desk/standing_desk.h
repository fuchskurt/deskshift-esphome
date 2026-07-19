#pragma once

#include <string>
#include <vector>

#include "esphome/components/number/number.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/text_sensor/text_sensor.h"
#include "esphome/components/uart/uart.h"
#include "esphome/core/component.h"

namespace esphome {
namespace standing_desk {

// TX: builds and sends command frames. If the controller has been idle for a
// few seconds it is assumed to be asleep and a wake-up (stop) command is sent
// first, since a sleeping controller swallows the first command it receives.
// RX: parses the controller's frames (with checksum validation) and publishes
// height, preset and movement status to the configured entities.
//
// Frame format (both directions):
//   F1 F1 CMD LEN <LEN payload bytes> CHECKSUM 7E   (ESP -> desk)
//   F2 F2 CMD LEN <LEN payload bytes> CHECKSUM 7E   (desk -> ESP)
// where CHECKSUM = (CMD + LEN + payload bytes) % 256.
class StandingDesk : public Component, public uart::UARTDevice {
 public:
  void set_height_number(number::Number *height_number) { this->height_number_ = height_number; }
  void set_preset_sensor(uint8_t index, sensor::Sensor *sens) { this->preset_sensors_[index] = sens; }
  void set_status_sensor(text_sensor::TextSensor *status_sensor) { this->status_sensor_ = status_sensor; }
  void set_offset_up_number(number::Number *offset) { this->offset_up_number_ = offset; }
  void set_offset_down_number(number::Number *offset) { this->offset_down_number_ = offset; }
  void set_min_height_number(number::Number *num) { this->min_height_number_ = num; }
  void set_max_height_number(number::Number *num) { this->max_height_number_ = num; }

  void setup() override;
  void loop() override;
  float get_setup_priority() const override { return setup_priority::DATA; }

  // Desk commands.
  void nudge_up();
  void nudge_down();
  void stop();
  void request_height();
  void request_physical_limits();
  void recall_preset(uint8_t preset);
  void save_preset(uint8_t preset);
  void set_height(float height_cm);

 protected:
  void handle_frame_();
  void handle_height_(float height);
  void publish_status_(const char *status);
  void send_command_(uint8_t cmd);
  void transmit_frame_(uint8_t cmd, std::vector<uint8_t> payload);
  void apply_limit_(number::Number *num, float value, const char *which);
  static int offset_mm_(number::Number *offset);

  number::Number *height_number_{nullptr};
  number::Number *offset_up_number_{nullptr};
  number::Number *offset_down_number_{nullptr};
  number::Number *min_height_number_{nullptr};
  number::Number *max_height_number_{nullptr};
  sensor::Sensor *preset_sensors_[4]{nullptr, nullptr, nullptr, nullptr};
  text_sensor::TextSensor *status_sensor_{nullptr};

  std::vector<uint8_t> buffer_;
  uint32_t last_rx_ms_{0};
  float last_height_{0.0f};
  bool has_last_height_{false};
  std::string last_status_;
};

}  // namespace standing_desk
}  // namespace esphome
