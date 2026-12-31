#include "standing_desk.h"

#include <cstdio>

#include "esphome/core/defines.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"
#ifdef USE_API
#include "esphome/components/api/api_server.h"
#endif

namespace esphome::standing_desk {

static const char *const TAG = "standing_desk";

// The desk stops 500 ms after the last renewal.
static const uint32_t RENEW_MS = 100;
static const uint32_t STOP_RETRY_MS = 30;
static const uint8_t STOP_TRIES = 20;
// Requests of the restart for an installation.
static const uint8_t INSTALL_TRIES = 5;
// Requests of the identity after a seal without an answer, as long as RESTART_MS.
static const uint8_t CHECK_TRIES = 15;
// Further restarts if the loader does not answer after one.
static const uint8_t RESTARTS = 2;
// A loader is looked for while the desk is silent. A `Hold` that meets it delays a whole firmware by 5 s.
// A loader that begins its 5 s with each `Hold` starts a whole firmware only with an interval above 5 s.
static const uint32_t LOOK_MS = 7000;
static const uint32_t PAUSE_MS = 200;
// Time until the loader answers after a restart, and that for switching a silent desk off and on.
static const uint32_t RESTART_MS = 3000;
static const uint32_t SILENT_MS = 30000;
// Bit of the state of the loader: it has a whole firmware.
static const uint8_t LOADER_WHOLE = 2;
static const uint32_t GREET_MS = 1000;
static const uint32_t METRICS_MS = 60000;
static const uint32_t FAST_MS = 100;
// The desk counts a way and knows its height when it has rested for 0.1 s.
static const uint32_t REST_MS = 500;
// Longest time until a stopped desk rests.
static const uint32_t WAIT_MS = 3000;
// Interval of the heights of a moving desk.
static const uint32_t HEIGHT_MS = 500;
static const uint32_t SILENCE_MS = 3000;
// The desk answers within a few milliseconds, and 0.1 s after a sleep.
static const uint32_t ORDER_MS = 200;
static const uint8_t ORDER_TRIES = 10;
// A movement that has not begun by then does not begin any more.
static const uint32_t START_MS = 500;
// Orders that wait at the same time.
static const size_t ORDERS = 16;

// Distance at which the desk is at a height, in cm.
static const float NEAR_CM = 0.19f;

// The desk sends milliamperes and millivolts.
static const float MILLI = 0.001f;

static const uint8_t DOWN = 0;
static const uint8_t UP = 1;
static const uint8_t FLAG_HOT = 1;
static const uint8_t FLAG_SLOWED = 2;
static const uint8_t OUTCOME_RUNNING = 1;
static const uint8_t OUTCOME_REFUSED = 0x10;
static const uint8_t OUTCOME_WITHDRAWN = 0x20;

static const char *activity_name(Activity activity) {
  static const char *const NAMES[] = {"Sleeping",           "Idle",             "Lowering", "Raising",
                                      "Backing off downward", "Backing off upward", "Homing"};
  const auto code = static_cast<uint8_t>(activity);
  return code < sizeof(NAMES) / sizeof(NAMES[0]) ? NAMES[code] : "Unknown";
}

static const char *fault_name(uint8_t code) {
  static const char *const NAMES[] = {"None",
                                      "Overcurrent of motor 1",
                                      "Overcurrent of motor 2",
                                      "Overcurrent of both motors",
                                      "Leg 1 blocked",
                                      "Leg 2 blocked",
                                      "Leg 1 too fast",
                                      "Leg 2 too fast",
                                      "Leg 1 moves the wrong way",
                                      "Leg 2 moves the wrong way",
                                      "Position sensor of leg 1",
                                      "Position sensor of leg 2",
                                      "Position of leg 1 lost",
                                      "Position of leg 2 lost",
                                      "Desk crooked",
                                      "Homing took too long",
                                      "Converter",
                                      "Flash",
                                      "Processor too slow"};
  return code < sizeof(NAMES) / sizeof(NAMES[0]) ? NAMES[code] : "Unknown";
}

static const char *refusal_name(uint8_t code) {
  static const char *const NAMES[] = {"",
                                      "already there",
                                      "fault, acknowledge it first",
                                      "motors need a rest",
                                      "locked",
                                      "homing needed",
                                      "sensors not ready",
                                      "supply too low"};
  return code < sizeof(NAMES) / sizeof(NAMES[0]) ? NAMES[code] : "unknown reason";
}

static std::string outcome_name(uint8_t code) {
  static const char *const NAMES[] = {"None", "Running", "Arrived", "Stopped", "Expired", "Obstacle", "Failed"};
  if (code < sizeof(NAMES) / sizeof(NAMES[0]))
    return NAMES[code];
  const std::string reason = refusal_name(code & 0x0F);
  return ((code & 0xF0) == OUTCOME_REFUSED ? "Refused: " : "Stopped: ") + reason;
}

static float to_cm(uint16_t tenths) { return tenths == NO_HEIGHT ? NAN : tenths / 100.0f; }

static uint16_t from_cm(float height_cm) {
  if (std::isnan(height_cm))
    return NO_HEIGHT;
  return static_cast<uint16_t>(clamp(lroundf(height_cm * 100.0f), 0L, 0xFFFEL));
}

static std::vector<uint8_t> word(uint16_t value) {
  return {static_cast<uint8_t>(value & 0xFF), static_cast<uint8_t>(value >> 8)};
}

static bool is_preset(uint8_t preset) {
  if (preset >= 1 && preset <= NUM_PRESETS)
    return true;
  ESP_LOGW(TAG, "Invalid preset %u", preset);
  return false;
}

// Name of a request that the desk rejects, for the user.
static const char *rejection_name(RequestKind kind, const std::vector<uint8_t> &content) {
  switch (kind) {
    case RequestKind::RECALL:
      return "preset empty";
    case RequestKind::RESTART:
    case RequestKind::RESET:
      return "only at rest";
    case RequestKind::STORE:
      return content[1] == 0xFF && content[2] == 0xFF ? "homing needed" : "value not possible";
    default:
      return "value not possible";
  }
}

// NAN means that the value is not known.
static void publish(number::Number *num, float value) {
  if (num == nullptr)
    return;
  const bool is_same = num->state == value || (std::isnan(num->state) && std::isnan(value));
  if (!num->has_state() || !is_same)
    num->publish_state(value);
}

static void publish(sensor::Sensor *sens, float value) {
  if (sens == nullptr)
    return;
  const float known = sens->has_state() ? sens->get_raw_state() : INFINITY;
  if (known != value && !(std::isnan(known) && std::isnan(value)))
    sens->publish_state(value);
}

static void publish(text_sensor::TextSensor *sens, const std::string &value) {
  if (sens != nullptr)
    sens->publish_state(value);
}

static void publish(binary_sensor::BinarySensor *sens, bool value) {
  if (sens != nullptr)
    sens->publish_state(value);
}

static void invalidate(binary_sensor::BinarySensor *sens) {
  if (sens != nullptr)
    sens->invalidate_state();
}

void StandingDesk::setup() {
  publish(this->status_sensor_, "Initialising");
  // Template numbers begin with their lowest value.
  for (auto *num : {this->height_number_, this->lowest_number_, this->highest_number_, this->speed_number_,
                    this->descent_number_})
    publish(num, NAN);
  publish(this->connected_sensor_, false);
}

void StandingDesk::dump_config() {
  ESP_LOGCONFIG(TAG,
                "Standing desk:\n"
                "  Protocol version: %u\n"
                "  Stream interval: %u ms\n"
                "  Stop on disconnect: %s",
                PROTOCOL_VERSION, static_cast<unsigned>(this->stream_interval_),
                YESNO(this->is_stopping_on_disconnect_));
}

void StandingDesk::loop() {
  if (this->is_installing()) {
    this->run_install_(millis());
    this->tell_outcomes_();
    return;
  }
  uint8_t byte;
  Packet packet;
  while (this->available() && this->read_byte(&byte)) {
    uint8_t kind;
    uint8_t number;
    uint8_t state;
    if (this->link_ == Link::SILENT && this->answers_.receive(byte, kind, number, state) && kind == 'H')
      this->is_empty_ = (state & LOADER_WHOLE) == 0;
    if (this->parser_.receive(byte, packet)) {
      this->last_frame_ms_ = millis();
      if (this->link_ == Link::SILENT)
        this->set_link_(Link::GREETING);
      this->handle_packet_(packet);
    }
  }

  const uint32_t now = millis();
  // Nobody can stop the desk from afar any more.
  if (this->is_renewing_ && this->is_watched_ && !this->has_client_()) {
    ESP_LOGW(TAG, "Movement stopped: Home Assistant is gone");
    this->stop();
  }
  if (this->stops_left_ > 0 && now - this->last_stop_ms_ >= STOP_RETRY_MS)
    this->send_stop_();
  if (this->is_renewing_ && now - this->last_renewal_ms_ >= RENEW_MS) {
    this->last_renewal_ms_ = now;
    this->request_(RequestKind::RENEW, word(this->ticket_));
  }
  if (this->link_ != Link::SILENT && now - this->last_frame_ms_ >= SILENCE_MS) {
    ESP_LOGW(TAG, "The desk does not answer");
    this->forget_();
    this->set_link_(Link::SILENT);
  }
  if (now - this->last_greeting_ms_ >= GREET_MS)
    this->greet_(now);
  if (this->link_ == Link::SILENT)
    this->look_for_loader_(now);
  if (this->has_moved_ && !this->is_active() && now - this->last_activity_ms_ >= REST_MS) {
    this->has_moved_ = false;
    this->request_(RequestKind::METRICS);
  }
  if (this->waiting_presets_ != 0)
    this->store_waiting_(now);
  this->send_order_(now);
  this->tell_outcomes_();
}

bool StandingDesk::install(const uint8_t *file, size_t length) {
  if (this->is_installing() || length <= FILE_HEAD)
    return false;
  if (this->is_active() || this->is_renewing_) {
    ESP_LOGW(TAG, "Installation refused: the desk moves");
    this->refuse_("desk moves");
    return false;
  }
  this->file_ = file;
  this->file_length_ = length;
  this->install_tries_ = 0;
  // Each installation of a desk without a firmware needs a new answer of its loader.
  this->is_empty_ = false;
  this->last_install_ms_ = 0;
  this->stops_left_ = 0;
  // A desk without a firmware is in its loader already.
  const bool is_running = this->link_ != Link::SILENT;
  this->forget_();
  this->set_link_(Link::SILENT);
  publish(this->status_sensor_, "Updating");
  this->fast_loop_.start();
  this->restarts_left_ = is_running ? RESTARTS : 0;
  this->install_ = is_running ? Install::RESTARTING : Install::RUNNING;
  if (!is_running)
    this->installer_.begin(file, length, SILENT_MS, millis());
  ESP_LOGI(TAG, "Installing a firmware");
  return true;
}

void StandingDesk::run_install_(uint32_t now) {
  uint8_t byte;
  Packet packet;
  while (this->available() && this->read_byte(&byte)) {
    if (this->install_ == Install::RUNNING) {
      this->installer_.receive(byte, now);
    } else if (!this->parser_.receive(byte, packet)) {
      continue;
    } else if (this->install_ == Install::STARTING) {
      // Only a whole firmware runs.
      this->end_install_(nullptr);
      return;
    } else if (this->install_tries_ > 0 && packet.tag == this->install_tag_) {
      if (static_cast<ReplyKind>(packet.kind) == ReplyKind::INVALID) {
        this->end_install_("the desk is not at rest");
        return;
      }
      // It restarts now, or it did already.
      this->install_ = Install::RUNNING;
      this->installer_.begin(this->file_, this->file_length_, RESTART_MS, now);
    }
  }
  if (this->install_ != Install::RUNNING) {
    const bool is_starting = this->install_ == Install::STARTING;
    if (this->install_tries_ > 0 && now - this->last_install_ms_ < ORDER_MS)
      return;
    if (is_starting && this->install_tries_ >= CHECK_TRIES) {
      this->end_install_("neither the loader nor the firmware answers after the seal");
      return;
    }
    if (!is_starting && this->install_tries_ >= INSTALL_TRIES) {
      // A firmware that does not obey is replaced after its next reset.
      ESP_LOGW(TAG, "The desk does not restart: switch it off and on within %u s",
               static_cast<unsigned>(SILENT_MS / 1000));
      this->restarts_left_ = 0;
      this->install_ = Install::RUNNING;
      this->installer_.begin(this->file_, this->file_length_, SILENT_MS, now);
      return;
    }
    this->install_tries_++;
    this->last_install_ms_ = now;
    this->install_tag_ = this->request_(is_starting ? RequestKind::IDENTIFY : RequestKind::RESTART);
    return;
  }
  const std::vector<uint8_t> frame = this->installer_.poll(now);
  if (!frame.empty())
    this->write_array(frame);
  switch (this->installer_.state()) {
    case Installer::State::DONE:
      this->end_install_(nullptr);
      break;
    case Installer::State::ABSENT:
      // This ESP was busy while the loader listened.
      if (this->restarts_left_ > 0) {
        this->restarts_left_--;
        this->install_tries_ = 0;
        this->install_ = Install::RESTARTING;
        break;
      }
      this->end_install_("the loader does not answer. If that repeats, it is missing and needs a probe once");
      break;
    case Installer::State::FAILED:
      this->end_install_("the loader does not take the firmware");
      break;
    case Installer::State::UNSURE:
      this->install_tries_ = 0;
      this->install_ = Install::STARTING;
      break;
    case Installer::State::FOREIGN: {
      char text[96];
      snprintf(text, sizeof(text), "the loader has version %u of its messages, which this component does not know",
               static_cast<unsigned>(this->installer_.loader_version()));
      this->end_install_(text);
      break;
    }
    default:
      break;
  }
}

void StandingDesk::end_install_(const char *error) {
  if (error == nullptr) {
    ESP_LOGI(TAG, "The firmware is sent, the desk starts it");
  } else {
    ESP_LOGE(TAG, "Installation failed: %s", error);
    this->report_("Update failed", true);
  }
  this->install_ = Install::NONE;
  this->installer_.end();
  this->fast_loop_.stop();
  this->last_look_ms_ = millis();
  publish(this->status_sensor_, "Disconnected");
}

// A loader without a whole firmware waits for one. A loader with one starts it a little later.
void StandingDesk::look_for_loader_(uint32_t now) {
  // It finds a request only after a pause.
  if (now - this->last_look_ms_ < LOOK_MS || now - this->last_greeting_ms_ < PAUSE_MS)
    return;
  this->last_look_ms_ = now;
  this->write_array(Installer::frame('H', 0, {}));
}

// Ask for all that is missing, and for the state as a sign of life.
void StandingDesk::greet_(uint32_t now) {
  this->last_greeting_ms_ = now;
  if (this->has_stream_ && now - this->last_diagnosis_ms_ >= 2 * this->interval_() + SILENCE_MS)
    this->has_stream_ = false;
  if (!this->has_identity_)
    this->request_(RequestKind::IDENTIFY);
  this->request_(RequestKind::STATUS);
  if (this->link_ == Link::SILENT)
    return;
  if (!this->has_incident_)
    this->request_(RequestKind::INCIDENT, {0});
  if (!this->has_settings_)
    this->request_(RequestKind::SETTINGS);
  if (!this->has_stream_)
    this->stream_tag_ = this->request_(RequestKind::STREAM, word(static_cast<uint16_t>(this->interval_())));
  if (this->last_metrics_ms_ == 0 || now - this->last_metrics_ms_ >= METRICS_MS) {
    this->request_(RequestKind::METRICS);
    this->request_(RequestKind::SETTINGS);
  }
}

// The desk has restarted or is away.
void StandingDesk::forget_() {
  this->has_identity_ = false;
  this->has_settings_ = false;
  this->is_range_known_ = false;
  this->has_stream_ = false;
  this->is_renewing_ = false;
  this->drop_starts_();
  this->waiting_presets_ = 0;
  this->has_incident_ = false;
  this->has_moved_ = false;
  // The last movement of a desk that comes back is no news.
  this->has_outcome_ = false;
  this->last_metrics_ms_ = 0;
  this->desk_time_ = 0;
}

// Nothing measures the desk any more. Its settings and counts stay true.
void StandingDesk::forget_values_() {
  static const Metric MEASURED[] = {CURRENT_1,  CURRENT_2,  DUTY_1,     DUTY_2, SPEED_1,     SPEED_2,         POSITION_1,
                                    POSITION_2, PRESSURE_A, PRESSURE_B, SUPPLY, TEMPERATURE, WORKED_RECENTLY, LIFT_WAIT};
  this->height_ = NO_HEIGHT;
  this->last_activity_ = Activity::UNKNOWN;
  this->last_outcome_ = -1;
  this->publish_height_();
  for (const Metric metric : MEASURED)
    this->publish_metric_(metric, NAN);
  for (auto *sens : {this->homing_needed_sensor_, this->hot_sensor_, this->slowed_sensor_, this->problem_sensor_})
    invalidate(sens);
  // The fault itself stays known, so that on_fault does not tell it twice.
  this->is_fault_told_ = false;
  publish(this->fault_sensor_, "Unknown");
}

// Whether a client that sees the state of the desk is connected.
bool StandingDesk::has_client_() const {
#ifdef USE_API
  return api::global_api_server != nullptr && api::global_api_server->is_connected(true);
#else
  return false;
#endif
}

uint32_t StandingDesk::interval_() const { return this->is_fast_ ? FAST_MS : this->stream_interval_; }

void StandingDesk::report_(const std::string &outcome, bool is_refused) {
  this->outcomes_.push_back({outcome, is_refused});
}

// An automation may start a movement, which must not happen within the queue of orders.
void StandingDesk::tell_outcomes_() {
  const std::vector<Result> outcomes = std::move(this->outcomes_);
  this->outcomes_.clear();
  for (const Result &result : outcomes)
    this->outcome_callback_.call(result.outcome, result.is_refused);
}

void StandingDesk::refuse_(const char *reason) { this->report_(std::string("Refused: ") + reason, true); }

void StandingDesk::set_link_(Link link) {
  if (link == this->link_)
    return;
  const bool was_ready = this->link_ == Link::READY;
  this->link_ = link;
  if (was_ready || link == Link::READY)
    publish(this->connected_sensor_, link == Link::READY);
  // Nothing that was asked for before happens after a pause.
  if (link == Link::SILENT)
    this->firmware_.clear();
  if (link == Link::SILENT || link == Link::INCOMPATIBLE) {
    if (!this->orders_.empty())
      this->report_("No answer", true);
    this->orders_.clear();
    this->order_tries_ = 0;
    this->forget_values_();
    publish(this->status_sensor_, link == Link::SILENT ? "Disconnected" : "Incompatible");
  }
}

// One request after the other, so that the desk takes them in their order.
void StandingDesk::order_(RequestKind kind, const std::vector<uint8_t> &content, bool is_start) {
  if (!this->is_ready_("Request"))
    return;
  // A newer value replaces one that still waits.
  const bool is_preset = kind == RequestKind::STORE || kind == RequestKind::FORGET;
  for (size_t i = this->order_tries_ > 0 ? 1 : 0; i < this->orders_.size(); i++) {
    const Order &old = this->orders_[i];
    const bool was_preset = old.kind == RequestKind::STORE || old.kind == RequestKind::FORGET;
    if (is_preset ? was_preset && old.content[0] == content[0] : old.kind == kind) {
      this->orders_.erase(this->orders_.begin() + i);
      break;
    }
  }
  if (this->orders_.size() >= ORDERS) {
    ESP_LOGW(TAG, "Request ignored: too many are waiting");
    this->refuse_("too many requests");
    return;
  }
  this->orders_.push_back({kind, content, is_start, millis()});
  // Answers that have arrived are read first, in loop().
  if (this->order_tries_ == 0)
    this->send_order_(millis());
}

void StandingDesk::send_order_(uint32_t now) {
  while (!this->orders_.empty()) {
    const Order &order = this->orders_.front();
    if (this->order_tries_ > 0 && now - this->last_order_ms_ < ORDER_MS)
      return;
    // A second start would begin the movement again or add its way twice, and
    // a second restart would restart the desk twice.
    const bool is_single =
        order.is_start || order.kind == RequestKind::RESTART || order.kind == RequestKind::RESET;
    const bool is_late = order.is_start && now - order.since_ms >= START_MS;
    if (this->order_tries_ < (is_single ? 1 : ORDER_TRIES) && !is_late) {
      this->order_tries_++;
      this->last_order_ms_ = now;
      this->order_tag_ = this->request_(order.kind, order.content);
      return;
    }
    ESP_LOGW(TAG, "No answer to request 0x%02X", static_cast<unsigned>(order.kind));
    this->orders_.pop_front();
    this->order_tries_ = 0;
    this->report_("No answer", true);
  }
}

void StandingDesk::end_order_(uint8_t tag) {
  if (this->orders_.empty() || this->order_tries_ == 0 || tag != this->order_tag_)
    return;
  // The desk tells its settings after each change, but that can get lost.
  if (!this->orders_.front().is_start)
    this->has_settings_ = false;
  this->orders_.pop_front();
  this->order_tries_ = 0;
  this->send_order_(millis());
}

void StandingDesk::handle_packet_(const Packet &packet) {
  const Reader reader(packet.content);
  // Another protocol may give these another meaning.
  if (this->link_ == Link::INCOMPATIBLE && static_cast<ReplyKind>(packet.kind) != ReplyKind::IDENTITY)
    return;
  switch (static_cast<ReplyKind>(packet.kind)) {
    case ReplyKind::DONE:
      if (this->stops_left_ > 0 && packet.tag == this->stop_tag_)
        this->stops_left_ = 0;
      if (packet.tag == this->stream_tag_) {
        this->has_stream_ = true;
        this->last_diagnosis_ms_ = millis();
      }
      this->end_order_(packet.tag);
      break;
    case ReplyKind::INVALID:
      if (!this->orders_.empty() && this->order_tries_ > 0 && packet.tag == this->order_tag_) {
        const Order order = this->orders_.front();
        ESP_LOGW(TAG, "The desk rejected request 0x%02X", static_cast<unsigned>(order.kind));
        this->end_order_(packet.tag);
        // The old movement does not go on behind a refused one.
        if (order.is_start)
          this->stop();
        this->refuse_(rejection_name(order.kind, order.content));
      }
      break;
    case ReplyKind::STARTED: {
      Reader content = reader;
      const uint16_t ticket = content.word();
      // A stop after the start takes it back.
      if (content.ok() && !this->orders_.empty() && this->orders_.front().is_start &&
          this->order_tries_ > 0 && packet.tag == this->order_tag_) {
        this->ticket_ = ticket;
        this->is_renewing_ = true;
        // The time runs since the start, so the first renewal is due now.
        this->last_renewal_ms_ = millis() - RENEW_MS;
        this->end_order_(packet.tag);
      }
      break;
    }
    case ReplyKind::IDENTITY:
      // The desk sends it without a request after its start.
      if (packet.tag == 0)
        this->forget_();
      this->handle_identity_(reader);
      break;
    case ReplyKind::STATUS:
      this->handle_status_(reader);
      break;
    case ReplyKind::SETTINGS:
      this->handle_settings_(reader);
      break;
    case ReplyKind::DIAGNOSIS:
      this->handle_diagnosis_(reader);
      break;
    case ReplyKind::METRICS:
      this->handle_metrics_(reader);
      break;
    case ReplyKind::INCIDENT:
      this->handle_incident_(reader);
      break;
    default:
      ESP_LOGD(TAG, "Unhandled message 0x%02X", packet.kind);
      break;
  }
}

void StandingDesk::handle_identity_(Reader reader) {
  const uint8_t protocol = reader.byte();
  const uint8_t major = reader.byte();
  const uint8_t minor = reader.byte();
  const uint8_t patch = reader.byte();
  const float lowest = to_cm(reader.word());
  const float highest = to_cm(reader.word());
  const uint8_t reset = reader.byte();
  if (!reader.ok())
    return;
  this->has_identity_ = true;
  this->lowest_ = lowest;
  this->highest_ = highest;
  this->set_link_(protocol == PROTOCOL_VERSION ? Link::READY : Link::INCOMPATIBLE);
  if (this->link_ == Link::INCOMPATIBLE)
    ESP_LOGE(TAG, "The desk speaks protocol %u, this component %u", protocol, PROTOCOL_VERSION);
  ESP_LOGI(TAG, "Desk firmware %u.%u.%u, %.1f-%.1f cm, reset flags 0x%02X", major, minor, patch, lowest, highest,
           reset);
  char version[12];
  snprintf(version, sizeof(version), "%u.%u.%u", major, minor, patch);
  this->firmware_ = version;
  this->is_empty_ = false;
  publish(this->firmware_sensor_, version);
  for (auto *num : {this->height_number_, this->lowest_number_, this->highest_number_}) {
    if (num != nullptr) {
      num->traits.set_min_value(lowest);
      num->traits.set_max_value(highest);
    }
  }
}

void StandingDesk::handle_status_(Reader reader) {
  const auto activity = static_cast<Activity>(reader.byte());
  const uint8_t fault = reader.byte();
  const uint8_t flags = reader.byte();
  const uint16_t height = reader.word();
  const uint16_t ticket = reader.word();
  const uint8_t outcome = reader.byte();
  if (!reader.ok())
    return;

  this->height_ = height;
  if (this->homing_needed_sensor_ != nullptr)
    this->homing_needed_sensor_->publish_state(height == NO_HEIGHT);
  publish(this->hot_sensor_, (flags & FLAG_HOT) != 0);
  publish(this->slowed_sensor_, (flags & FLAG_SLOWED) != 0);
  publish(this->problem_sensor_, fault != 0);
  if (activity != this->last_activity_) {
    this->last_activity_ = activity;
    this->last_activity_ms_ = millis();
    publish(this->status_sensor_, activity_name(activity));
  }
  this->has_moved_ |= this->is_active();
  this->publish_height_();
  if (fault != this->last_fault_ || !this->is_fault_told_) {
    const bool is_new = fault != 0 && fault != this->last_fault_;
    this->last_fault_ = fault;
    this->is_fault_told_ = true;
    publish(this->fault_sensor_, fault_name(fault));
    if (is_new) {
      ESP_LOGE(TAG, "Fault: %s", fault_name(fault));
      this->has_incident_ = false;
      this->request_(RequestKind::INCIDENT, {0});
      this->fault_callback_.call(fault_name(fault));
    }
  }
  // Each movement has its own ticket, so a second refusal is news, too.
  const bool is_news = this->has_outcome_ && (outcome != this->last_outcome_ || ticket != this->last_ticket_);
  this->has_outcome_ = true;
  this->last_ticket_ = ticket;
  const int16_t result = outcome;
  if (result != this->last_outcome_) {
    this->last_outcome_ = result;
    publish(this->outcome_sensor_, outcome_name(outcome));
  }
  if (this->is_renewing_ && ticket == this->ticket_ && outcome != OUTCOME_RUNNING) {
    ESP_LOGD(TAG, "Movement %u ended: %s", ticket, outcome_name(outcome).c_str());
    this->is_renewing_ = false;
  }
  if (is_news && outcome > OUTCOME_RUNNING)
    this->report_(outcome_name(outcome), (outcome & 0xF0) == OUTCOME_REFUSED);
}

// A moving desk tells its height twenty times a second.
void StandingDesk::publish_height_() {
  const uint32_t now = millis();
  if (this->is_active() && this->height_ != NO_HEIGHT && now - this->last_height_ms_ < HEIGHT_MS)
    return;
  this->last_height_ms_ = now;
  publish(this->height_number_, to_cm(this->height_));
  publish(this->height_sensor_, to_cm(this->height_));
}

void StandingDesk::handle_settings_(Reader reader) {
  const bool is_locked = reader.byte() != 0;
  const uint8_t sensitivity = reader.byte();
  const uint8_t speed = reader.byte();
  const float lowest = to_cm(reader.word());
  const float highest = to_cm(reader.word());
  std::array<float, NUM_PRESETS> presets{};
  for (auto &preset : presets)
    preset = to_cm(reader.word());
  if (!reader.ok())
    return;
  // An older firmware does not send it.
  const uint8_t descent = reader.byte();
  publish(this->descent_number_, reader.ok() && descent >= LEAST_SPEED ? descent : speed);
  if (this->lock_switch_ != nullptr)
    this->lock_switch_->publish_state(is_locked);
  if (this->sensitivity_select_ != nullptr && sensitivity >= 1)
    this->sensitivity_select_->publish_state(sensitivity - 1);
  publish(this->speed_number_, speed);
  this->has_settings_ = true;
  bool is_changing = false;
  for (const Order &order : this->orders_)
    is_changing |= order.kind == RequestKind::SET_RANGE;
  if (!is_changing)
    this->range_ = {lowest, highest};
  this->is_range_known_ = true;
  publish(this->lowest_number_, std::isnan(lowest) ? this->lowest_ : lowest);
  publish(this->highest_number_, std::isnan(highest) ? this->highest_ : highest);
  for (size_t i = 0; i < NUM_PRESETS; i++)
    publish(this->preset_sensors_[i], presets[i]);
}

void StandingDesk::publish_metric_(Metric metric, float value) { publish(this->metrics_[metric], value); }

void StandingDesk::handle_diagnosis_(Reader reader) {
  const uint32_t time = reader.number();  // milliseconds since the start of the desk
  std::array<int16_t, 4> movement{};
  for (auto &value : movement)
    value = reader.signed_word();
  std::array<uint16_t, 9> levels{};
  for (auto &value : levels)
    value = reader.word();
  if (!reader.ok())
    return;

  this->last_diagnosis_ms_ = millis();
  if (time < this->desk_time_ && this->desk_time_ - time < 0x80000000)
    this->forget_();
  this->desk_time_ = time;
  this->publish_metric_(POSITION_1, movement[0]);
  this->publish_metric_(POSITION_2, movement[1]);
  this->publish_metric_(SPEED_1, movement[2]);
  this->publish_metric_(SPEED_2, movement[3]);
  this->publish_metric_(DUTY_1, levels[0] / 40.0f);
  this->publish_metric_(DUTY_2, levels[1] / 40.0f);
  // The converter is off while the desk sleeps.
  static const Metric READINGS[] = {CURRENT_1, CURRENT_2, PRESSURE_A, PRESSURE_B, SUPPLY};
  static const float SCALES[] = {MILLI, MILLI, 1.0f, 1.0f, MILLI};
  this->publish_metric_(TEMPERATURE, levels[6] == NO_VALUE ? NAN : static_cast<int16_t>(levels[7]) / 10.0f);
  for (size_t i = 0; i < 5; i++)
    this->publish_metric_(READINGS[i],
                          levels[2 + i] == NO_VALUE ? NAN : levels[2 + i] * SCALES[i]);
  this->publish_metric_(WORKED_RECENTLY, levels[8]);
  // An older firmware does not send it.
  const uint16_t wait = reader.word();
  if (reader.ok())
    this->publish_metric_(LIFT_WAIT, wait == NO_VALUE ? NAN : wait);
}

// The height and the readings are the last ones that the desk has noted for the fault.
void StandingDesk::handle_incident_(Reader reader) {
  const uint8_t number = reader.byte();
  const uint8_t fault = reader.byte();
  if (!reader.ok() || number != 0)
    return;
  if (fault == 0) {
    // The desk has restarted, and the text keeps the fault before that.
    this->has_incident_ = true;
    return;
  }
  reader.number();  // seconds since the start of the desk
  const float height = to_cm(reader.word());
  std::array<uint16_t, 6> readings{};
  for (auto &value : readings)
    value = reader.word();
  if (!reader.ok())
    return;
  this->has_incident_ = true;
  char place[16] = "";
  if (!std::isnan(height))
    snprintf(place, sizeof(place), " at %.1f cm", height);
  char text[96];
  snprintf(text, sizeof(text), "%s%s, %.1f A / %.1f A, %.1f V", fault_name(fault), place, readings[0] * MILLI,
           readings[1] * MILLI, readings[4] * MILLI);
  ESP_LOGI(TAG, "Last fault: %s", text);
  publish(this->last_fault_sensor_, text);
}

void StandingDesk::handle_metrics_(Reader reader) {
  const uint32_t uptime = reader.number();
  const uint32_t movements = reader.number();
  const uint32_t distance = reader.number();
  const uint32_t worked = reader.number();
  std::array<uint16_t, 8> values{};
  for (auto &value : values)
    value = reader.word();
  const uint32_t frames = reader.number();
  const uint16_t damaged = reader.word();
  if (!reader.ok())
    return;
  this->last_metrics_ms_ = millis();
  this->publish_metric_(UPTIME, uptime);
  this->publish_metric_(MOVEMENTS, movements);
  this->publish_metric_(DISTANCE, distance / 1000.0f);
  this->publish_metric_(WORKED, worked);
  this->publish_metric_(OBSTACLES, values[0]);
  this->publish_metric_(FAULTS, values[1]);
  this->publish_metric_(HOMINGS, values[2]);
  this->publish_metric_(PEAK_CURRENT_1, values[3] * MILLI);
  this->publish_metric_(PEAK_CURRENT_2, values[4] * MILLI);
  if (values[5] != 0xFFFF)
    this->publish_metric_(LOWEST_SUPPLY, values[5] * MILLI);
  this->publish_metric_(HIGHEST_TEMPERATURE, static_cast<int16_t>(values[6]) / 10.0f);
  this->publish_metric_(CROOKED, values[7]);
  this->publish_metric_(FRAMES, frames);
  this->publish_metric_(DAMAGED_FRAMES, damaged + this->parser_.damaged());
}

uint8_t StandingDesk::request_(RequestKind kind, const std::vector<uint8_t> &content) {
  // The desk uses 0 for messages that nobody has asked for.
  this->tag_ = this->tag_ == 255 ? 1 : this->tag_ + 1;
  this->write_array(encode_frame({static_cast<uint8_t>(kind), this->tag_, content}));
  return this->tag_;
}

bool StandingDesk::is_ready_(const char *what) {
  if (this->link_ == Link::READY)
    return true;
  ESP_LOGW(TAG, "%s ignored: no compatible desk connected", what);
  this->refuse_("not connected");
  return false;
}

void StandingDesk::start_(RequestKind kind, const std::vector<uint8_t> &content) {
  if (!this->is_ready_("Movement"))
    return;
  this->is_renewing_ = false;
  // A stop that is still repeated would end the new movement.
  this->stops_left_ = 0;
  this->waiting_presets_ = 0;
  this->drop_starts_();
  // A local button also works without Home Assistant.
  this->is_watched_ = this->is_stopping_on_disconnect_ && this->has_client_();
  this->order_(kind, content, true);
}

// Forget the movements that have no ticket yet.
void StandingDesk::drop_starts_() {
  for (auto order = this->orders_.begin(); order != this->orders_.end();) {
    if (!order->is_start) {
      ++order;
      continue;
    }
    if (order == this->orders_.begin())
      this->order_tries_ = 0;
    order = this->orders_.erase(order);
  }
}

bool StandingDesk::has_start_() const {
  for (const Order &order : this->orders_) {
    if (order.is_start)
      return true;
  }
  return false;
}

void StandingDesk::home() { this->start_(RequestKind::HOME); }
void StandingDesk::move_up() { this->start_(RequestKind::TOWARD, {UP}); }
void StandingDesk::move_down() { this->start_(RequestKind::TOWARD, {DOWN}); }

void StandingDesk::set_height(float height_cm) {
  if (!std::isnan(height_cm))
    this->start_(RequestKind::GO, word(from_cm(height_cm)));
}

void StandingDesk::set_position(float position) {
  if (std::isnan(position) || !this->is_ready_("Movement") || !this->has_range_())
    return;
  const float lowest = this->get_lowest();
  this->set_height(lowest + clamp(position, 0.0f, 1.0f) * (this->get_highest() - lowest));
}

void StandingDesk::move_by(float way_cm) {
  if (!std::isnan(way_cm))
    this->start_(RequestKind::SHIFT,
                 word(static_cast<uint16_t>(static_cast<int16_t>(clamp(lroundf(way_cm * 100.0f), -32768L, 32767L)))));
}

void StandingDesk::recall_preset(uint8_t preset) {
  if (is_preset(preset))
    this->start_(RequestKind::RECALL, {static_cast<uint8_t>(preset - 1)});
}

float StandingDesk::get_height() const { return this->is_connected() ? to_cm(this->height_) : NAN; }

float StandingDesk::get_lowest() const {
  if (!this->is_range_known_)
    return NAN;
  return std::isnan(this->range_[0]) ? this->lowest_ : this->range_[0];
}

float StandingDesk::get_highest() const {
  if (!this->is_range_known_)
    return NAN;
  return std::isnan(this->range_[1]) ? this->highest_ : this->range_[1];
}

float StandingDesk::get_position() const {
  const float height = this->get_height();
  const float lowest = this->get_lowest();
  const float highest = this->get_highest();
  if (std::isnan(height) || std::isnan(lowest) || std::isnan(highest) || highest <= lowest)
    return NAN;
  if (height <= lowest + NEAR_CM)
    return 0.0f;
  if (height >= highest - NEAR_CM)
    return 1.0f;
  // Only a desk at its end is closed or open.
  return clamp(roundf((height - lowest) / (highest - lowest) * 100.0f), 1.0f, 99.0f) / 100.0f;
}

void StandingDesk::send_stop_() {
  this->last_stop_ms_ = millis();
  this->stops_left_--;
  this->stop_tag_ = this->request_(RequestKind::STOP);
}

void StandingDesk::stop() {
  // Nothing moves, and the loader has the line.
  if (this->is_installing())
    return;
  // Without renewals the desk stops, even if no stop arrives.
  this->is_renewing_ = false;
  this->drop_starts_();
  this->stops_left_ = STOP_TRIES;
  this->send_stop_();
}

void StandingDesk::acknowledge() {
  this->is_renewing_ = false;
  this->drop_starts_();
  this->order_(RequestKind::ACKNOWLEDGE);
}

void StandingDesk::save_preset(uint8_t preset) {
  if (!is_preset(preset) || !this->is_ready_("Preset"))
    return;
  const bool is_backing =
      this->last_activity_ == Activity::BACKING_DOWN || this->last_activity_ == Activity::BACKING_UP;
  if (this->is_renewing_ || this->has_start_() || is_backing) {
    ESP_LOGW(TAG, "Preset %u ignored: the desk moves", preset);
    this->refuse_("desk moves");
    return;
  }
  const uint32_t now = millis();
  if (!this->is_active() && now - this->last_activity_ms_ >= REST_MS) {
    this->save_preset(preset, NAN);
    return;
  }
  // A stopped desk still runs on.
  this->waiting_presets_ |= 1 << (preset - 1);
  this->waiting_since_ms_ = now;
}

// Store the presets that wait for the end of a stop.
void StandingDesk::store_waiting_(uint32_t now) {
  const bool is_backing =
      this->last_activity_ == Activity::BACKING_DOWN || this->last_activity_ == Activity::BACKING_UP;
  if (is_backing || now - this->waiting_since_ms_ >= WAIT_MS) {
    this->waiting_presets_ = 0;
    this->refuse_("desk moves");
  } else if (!this->is_active() && now - this->last_activity_ms_ >= REST_MS) {
    const uint8_t presets = this->waiting_presets_;
    this->waiting_presets_ = 0;
    for (uint8_t preset = 1; preset <= NUM_PRESETS; preset++) {
      if ((presets & (1 << (preset - 1))) != 0)
        this->save_preset(preset, NAN);
    }
  }
}

void StandingDesk::save_preset(uint8_t preset, float height_cm) {
  if (!is_preset(preset))
    return;
  std::vector<uint8_t> content = word(from_cm(height_cm));
  content.insert(content.begin(), preset - 1);
  this->order_(RequestKind::STORE, content);
}

void StandingDesk::clear_preset(uint8_t preset) {
  if (is_preset(preset))
    this->order_(RequestKind::FORGET, {static_cast<uint8_t>(preset - 1)});
}

void StandingDesk::set_lowest(float height_cm) {
  if (this->has_range_())
    this->set_range(height_cm, this->range_[1]);
}

void StandingDesk::set_highest(float height_cm) {
  if (this->has_range_())
    this->set_range(this->range_[0], height_cm);
}

// Whether the other limit is known, which goes to the desk with a new one.
bool StandingDesk::has_range_() {
  if (this->is_range_known_)
    return true;
  ESP_LOGW(TAG, "Limit ignored: the desk has not told its settings yet");
  this->refuse_("not connected");
  return false;
}

void StandingDesk::set_range(float lowest_cm, float highest_cm) {
  this->range_ = {lowest_cm, highest_cm};
  std::vector<uint8_t> content = word(from_cm(lowest_cm));
  const std::vector<uint8_t> highest = word(from_cm(highest_cm));
  content.insert(content.end(), highest.begin(), highest.end());
  this->order_(RequestKind::SET_RANGE, content);
}

void StandingDesk::clear_range() { this->set_range(NAN, NAN); }
void StandingDesk::set_locked(bool is_locked) { this->order_(RequestKind::LOCK, {static_cast<uint8_t>(is_locked)}); }
void StandingDesk::set_sensitivity(Sensitivity sensitivity) {
  this->order_(RequestKind::SET_SENSITIVITY, {static_cast<uint8_t>(sensitivity)});
}
void StandingDesk::set_speed(uint8_t percent) { this->order_(RequestKind::SET_SPEED, {percent}); }
void StandingDesk::set_descent(uint8_t percent) { this->order_(RequestKind::SET_DESCENT, {percent}); }
void StandingDesk::restart_desk() { this->order_(RequestKind::RESTART); }
void StandingDesk::forget_lessons() { this->order_(RequestKind::FORGET_LESSONS); }
void StandingDesk::reset_desk() { this->order_(RequestKind::RESET); }

}  // namespace esphome::standing_desk
