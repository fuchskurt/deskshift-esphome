#pragma once

#include <array>
#include <cmath>
#include <cstdint>
#include <deque>
#include <string>
#include <vector>

#include "installer.h"
#include "protocol.h"

#include "esphome/components/binary_sensor/binary_sensor.h"
#include "esphome/components/number/number.h"
#include "esphome/components/select/select.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/switch/switch.h"
#include "esphome/components/text_sensor/text_sensor.h"
#include "esphome/components/uart/uart.h"
#include "esphome/core/automation.h"
#include "esphome/core/component.h"
#include "esphome/core/helpers.h"

namespace esphome::standing_desk {

// What is known of the desk.
enum class Link : uint8_t {
  SILENT,        // it does not answer
  GREETING,      // it answers, and something is still missing
  READY,         // it takes movements
  INCOMPATIBLE,  // it speaks another version of the protocol
};

enum class Activity : uint8_t { SLEEPING, RESTING, LOWERING, RAISING, BACKING_DOWN, BACKING_UP, HOMING, UNKNOWN = 0xFF };

enum class Sensitivity : uint8_t { LOW = 1, MEDIUM = 2, HIGH = 3 };

static const uint8_t NUM_PRESETS = 4;
static const uint8_t LEAST_SPEED = 17;  // percent
static const uint16_t NO_HEIGHT = 0xFFFF;
static const uint16_t NO_VALUE = 0xFFFF;

// Names of METRICS in __init__.py.
enum Metric : uint8_t {
  CURRENT_1,
  CURRENT_2,
  DUTY_1,
  DUTY_2,
  SPEED_1,
  SPEED_2,
  POSITION_1,
  POSITION_2,
  PRESSURE_A,
  PRESSURE_B,
  SUPPLY,
  TEMPERATURE,
  WORKED_RECENTLY,
  LIFT_WAIT,
  UPTIME,
  MOVEMENTS,
  DISTANCE,
  WORKED,
  OBSTACLES,
  FAULTS,
  HOMINGS,
  PEAK_CURRENT_1,
  PEAK_CURRENT_2,
  LOWEST_SUPPLY,
  HIGHEST_TEMPERATURE,
  CROOKED,
  FRAMES,
  DAMAGED_FRAMES,
  NUM_METRICS,
};

// Remote control of a desk with the DeskShift firmware.
class StandingDesk : public Component, public uart::UARTDevice {
 public:
  void set_height_number(number::Number *num) { this->height_number_ = num; }
  void set_lowest_number(number::Number *num) { this->lowest_number_ = num; }
  void set_highest_number(number::Number *num) { this->highest_number_ = num; }
  void set_speed_number(number::Number *num) { this->speed_number_ = num; }
  void set_descent_number(number::Number *num) { this->descent_number_ = num; }
  void set_status_sensor(text_sensor::TextSensor *sens) { this->status_sensor_ = sens; }
  void set_outcome_sensor(text_sensor::TextSensor *sens) { this->outcome_sensor_ = sens; }
  void set_fault_sensor(text_sensor::TextSensor *sens) { this->fault_sensor_ = sens; }
  void set_last_fault_sensor(text_sensor::TextSensor *sens) { this->last_fault_sensor_ = sens; }
  void set_firmware_sensor(text_sensor::TextSensor *sens) { this->firmware_sensor_ = sens; }
  void set_connected_sensor(binary_sensor::BinarySensor *sens) { this->connected_sensor_ = sens; }
  void set_homing_needed_sensor(binary_sensor::BinarySensor *sens) { this->homing_needed_sensor_ = sens; }
  void set_hot_sensor(binary_sensor::BinarySensor *sens) { this->hot_sensor_ = sens; }
  void set_problem_sensor(binary_sensor::BinarySensor *sens) { this->problem_sensor_ = sens; }
  void set_slowed_sensor(binary_sensor::BinarySensor *sens) { this->slowed_sensor_ = sens; }
  void set_height_sensor(sensor::Sensor *sens) { this->height_sensor_ = sens; }
  void set_preset_sensor(uint8_t index, sensor::Sensor *sens) { this->preset_sensors_[index] = sens; }
  void set_lock_switch(switch_::Switch *sw) { this->lock_switch_ = sw; }
  void set_sensitivity_select(select::Select *sel) { this->sensitivity_select_ = sel; }
  void set_metric(Metric index, sensor::Sensor *sens) { this->metrics_[index] = sens; }
  // Whether a movement stops when the last connection with Home Assistant that it began with is lost.
  void set_stop_on_disconnect(bool is_stopping) { this->is_stopping_on_disconnect_ = is_stopping; }
  // Also while it runs.
  void set_stream_interval(uint32_t millis) {
    this->stream_interval_ = millis;
    this->has_stream_ = false;
  }
  // Measurements ten times a second, or at the interval of set_stream_interval.
  void set_fast_measurements(bool is_fast) {
    this->is_fast_ = is_fast;
    this->has_stream_ = false;
  }
  template<typename F> void add_on_fault_callback(F &&callback) {
    this->fault_callback_.add(std::forward<F>(callback));
  }
  // With the text, and whether it is a refusal: once for each movement that ends, and for each request that fails.
  template<typename F> void add_on_outcome_callback(F &&callback) {
    this->outcome_callback_.add(std::forward<F>(callback));
  }

  void setup() override;
  void loop() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::DATA; }

  // Movements. Each goes on until its end while the ESP renews it.
  void home();
  void set_height(float height_cm);
  void set_position(float position);  // 0 is the lowest height of the user, 1 the highest
  void move_by(float way_cm);  // a second one adds to the first
  void move_up();
  void move_down();
  void recall_preset(uint8_t preset);  // 1-4

  void stop();
  void acknowledge();

  // Settings, which the desk stores.
  void save_preset(uint8_t preset);  // the present height, after a stop that of the resting desk
  void save_preset(uint8_t preset, float height_cm);
  void clear_preset(uint8_t preset);
  void set_lowest(float height_cm);  // keeps the other limit
  void set_highest(float height_cm);
  void set_range(float lowest_cm, float highest_cm);
  void clear_range();
  void set_locked(bool is_locked);
  void set_sensitivity(Sensitivity sensitivity);  // HIGH needs the least force
  void set_speed(uint8_t percent);            // 17-100, also during a movement
  void set_descent(uint8_t percent);          // downwards, if it is lower than set_speed
  void restart_desk();
  void forget_lessons();  // all that the desk has learned from its ways
  void reset_desk();      // also position, settings, presets and counts, only at rest

  // Install the firmware of a `file` with this length, which has to stay there. Returns whether it begins.
  bool install(const uint8_t *file, size_t length);
  bool is_installing() const { return this->install_ != Install::NONE; }
  float get_install_progress() const { return this->installer_.progress(); }
  // Whether the loader of the desk waits for a firmware.
  bool is_empty() const { return this->is_empty_; }
  bool is_silent() const { return this->link_ == Link::SILENT; }
  // Version of the firmware, empty while it is not known.
  const std::string &get_firmware() const { return this->firmware_; }

  bool is_connected() const { return this->link_ == Link::READY; }
  bool is_moving() const { return this->is_renewing_; }
  bool is_raising() const {
    return this->last_activity_ == Activity::RAISING || this->last_activity_ == Activity::BACKING_UP;
  }
  bool is_lowering() const {
    return this->last_activity_ == Activity::LOWERING || this->last_activity_ == Activity::BACKING_DOWN;
  }
  // Whether the desk moves for any reason, also in the search for the reference.
  bool is_active() const {
    return this->is_raising() || this->is_lowering() || this->last_activity_ == Activity::HOMING;
  }
  // In cm, NAN when they are not known.
  float get_height() const;
  float get_lowest() const;  // limit of the user, or the end of the travel
  float get_highest() const;
  float get_position() const;  // 0 to 1 between both in steps of 1 %

 protected:
  void handle_packet_(const Packet &packet);
  void handle_identity_(Reader reader);
  void handle_status_(Reader reader);
  void handle_settings_(Reader reader);
  void handle_diagnosis_(Reader reader);
  void handle_metrics_(Reader reader);
  void handle_incident_(Reader reader);
  // Outcome that on_outcome still has to tell.
  struct Result {
    std::string outcome;
    bool is_refused;
  };
  // Request that is repeated until its answer.
  struct Order {
    RequestKind kind;
    std::vector<uint8_t> content;
    bool is_start;
    uint32_t since_ms;
  };

  // Part of an installation.
  enum class Install : uint8_t {
    NONE,
    RESTARTING,  // the firmware has to start the loader
    RUNNING,     // the loader has the line
    STARTING,    // the firmware has to answer after a seal without an answer
  };

  void run_install_(uint32_t now);
  void end_install_(const char *error);
  void look_for_loader_(uint32_t now);
  void greet_(uint32_t now);
  void set_link_(Link link);
  void forget_();
  void forget_values_();
  void report_(const std::string &outcome, bool is_refused);
  void tell_outcomes_();
  void refuse_(const char *reason);
  bool has_client_() const;
  bool has_start_() const;
  void store_waiting_(uint32_t now);
  uint32_t interval_() const;
  void send_order_(uint32_t now);
  void end_order_(uint8_t tag);
  void drop_starts_();
  bool has_range_();
  void order_(RequestKind kind, const std::vector<uint8_t> &content = {}, bool is_start = false);
  uint8_t request_(RequestKind kind, const std::vector<uint8_t> &content = {});
  void start_(RequestKind kind, const std::vector<uint8_t> &content = {});
  bool is_ready_(const char *what);
  void send_stop_();
  void publish_metric_(Metric metric, float value);
  void publish_height_();

  number::Number *height_number_{nullptr};
  number::Number *lowest_number_{nullptr};
  number::Number *highest_number_{nullptr};
  number::Number *speed_number_{nullptr};
  number::Number *descent_number_{nullptr};
  text_sensor::TextSensor *status_sensor_{nullptr};
  text_sensor::TextSensor *outcome_sensor_{nullptr};
  text_sensor::TextSensor *fault_sensor_{nullptr};
  text_sensor::TextSensor *last_fault_sensor_{nullptr};
  text_sensor::TextSensor *firmware_sensor_{nullptr};
  binary_sensor::BinarySensor *connected_sensor_{nullptr};
  binary_sensor::BinarySensor *homing_needed_sensor_{nullptr};
  binary_sensor::BinarySensor *hot_sensor_{nullptr};
  binary_sensor::BinarySensor *slowed_sensor_{nullptr};
  binary_sensor::BinarySensor *problem_sensor_{nullptr};
  switch_::Switch *lock_switch_{nullptr};
  select::Select *sensitivity_select_{nullptr};
  sensor::Sensor *height_sensor_{nullptr};
  std::array<sensor::Sensor *, NUM_PRESETS> preset_sensors_{};
  std::array<sensor::Sensor *, NUM_METRICS> metrics_{};
  CallbackManager<void(std::string)> fault_callback_;
  CallbackManager<void(std::string, bool)> outcome_callback_;

  Installer installer_;
  Installer::Answers answers_;
  HighFrequencyLoopRequester fast_loop_;
  std::string firmware_;
  const uint8_t *file_{nullptr};
  size_t file_length_{0};
  Parser parser_;
  std::deque<Order> orders_;
  std::vector<Result> outcomes_;
  uint32_t stream_interval_{1000};
  uint32_t desk_time_{0};
  uint32_t last_activity_ms_{0};
  uint32_t last_diagnosis_ms_{0};
  uint32_t last_frame_ms_{0};
  uint32_t last_order_ms_{0};
  uint32_t last_greeting_ms_{0};
  uint32_t last_height_ms_{0};
  uint32_t last_install_ms_{0};
  uint32_t last_look_ms_{0};
  uint32_t last_metrics_ms_{0};
  uint32_t last_renewal_ms_{0};
  uint32_t last_stop_ms_{0};
  uint32_t waiting_since_ms_{0};
  uint16_t ticket_{0};
  uint16_t last_ticket_{0};
  uint16_t height_{NO_HEIGHT};
  std::array<float, 2> range_{NAN, NAN};
  float lowest_{NAN};
  float highest_{NAN};
  Activity last_activity_{Activity::UNKNOWN};
  int16_t last_fault_{-1};
  int16_t last_outcome_{-1};
  uint8_t order_tag_{0};
  uint8_t order_tries_{0};
  uint8_t stream_tag_{0};
  uint8_t stop_tag_{0};
  uint8_t stops_left_{0};
  uint8_t tag_{0};
  uint8_t waiting_presets_{0};  // a bit for each preset that is stored at rest
  uint8_t install_tag_{0};
  uint8_t install_tries_{0};
  uint8_t restarts_left_{0};
  Install install_{Install::NONE};
  Link link_{Link::SILENT};
  bool has_identity_{false};
  bool has_incident_{false};
  bool has_moved_{false};
  bool has_outcome_{false};
  bool has_settings_{false};
  bool has_stream_{false};
  bool is_empty_{false};
  bool is_fast_{false};
  bool is_fault_told_{false};
  bool is_range_known_{false};
  bool is_renewing_{false};
  bool is_stopping_on_disconnect_{true};
  bool is_watched_{false};
};

class FaultTrigger : public Trigger<std::string> {
 public:
  explicit FaultTrigger(StandingDesk *desk) {
    desk->add_on_fault_callback([this](const std::string &fault) { this->trigger(fault); });
  }
};

class OutcomeTrigger : public Trigger<std::string, bool> {
 public:
  explicit OutcomeTrigger(StandingDesk *desk) {
    desk->add_on_outcome_callback(
        [this](const std::string &outcome, bool is_refused) { this->trigger(outcome, is_refused); });
  }
};

}  // namespace esphome::standing_desk
