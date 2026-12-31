#include "desk_update.h"
#ifdef USE_UPDATE

#include "esphome/core/hal.h"
#include "esphome/core/log.h"

namespace esphome::standing_desk {

static const char *const TAG = "standing_desk.update";

// Time until an installed firmware tells its version.
static const uint32_t START_MS = 15000;
// Time after which a silent desk can be installed again.
static const uint32_t SILENT_MS = 60000;
static const char *const UNKNOWN = "unknown";
// Installations that begin by themselves, because the desk has no firmware.
static const uint8_t REPAIRS = 3;
// Steps in which the progress is told, in percent.
static const float STEP = 5.0f;

void DeskUpdate::setup() {
  this->update_info_.title = "DeskShift";
  this->update_info_.latest_version = this->version_;
  this->heard_ = millis();
}

void DeskUpdate::dump_config() {
  ESP_LOGCONFIG(TAG,
                "Firmware for the desk:\n"
                "  Version: %s\n"
                "  Size: %u bytes",
                this->version_, static_cast<unsigned>(this->length_));
}

void DeskUpdate::loop() {
  if (this->desk_->is_installing()) {
    const float progress = this->desk_->get_install_progress();
    if (this->state_ != update::UPDATE_STATE_INSTALLING || progress >= this->update_info_.progress + STEP) {
      this->update_info_.has_progress = true;
      this->update_info_.progress = progress;
      this->tell_(update::UPDATE_STATE_INSTALLING);
    }
    this->is_waiting_ = true;
    this->since_ = millis();
    this->heard_ = this->since_;
    return;
  }
  // An installation that has lost its supply goes on by itself.
  if (this->desk_->is_empty() && this->repairs_ < REPAIRS) {
    this->repairs_++;
    ESP_LOGW(TAG, "The desk has no firmware");
    this->perform(true);
    return;
  }
  const std::string &version = this->desk_->get_firmware();
  if (this->is_waiting_) {
    if (version.empty() && !this->desk_->is_empty() && millis() - this->since_ < START_MS)
      return;
    this->is_waiting_ = false;
    this->check();
  } else if (!version.empty() && version != this->update_info_.current_version) {
    this->check();
  } else if (!this->desk_->is_silent()) {
    this->heard_ = millis();
  } else if (this->update_info_.current_version != UNKNOWN && millis() - this->heard_ >= SILENT_MS) {
    this->update_info_.current_version = UNKNOWN;
    this->check();
  }
}

void DeskUpdate::check() {
  if (this->desk_->is_installing())
    return;
  const std::string &version = this->desk_->get_firmware();
  this->update_info_.has_progress = false;
  this->update_info_.progress = 0.0f;
  if (!version.empty()) {
    this->repairs_ = 0;
    this->update_info_.current_version = version;
  } else if (this->desk_->is_empty()) {
    this->update_info_.current_version = "none";
  } else if (this->state_ == update::UPDATE_STATE_INSTALLING) {
    this->update_info_.current_version = UNKNOWN;
  }
  if (this->update_info_.current_version.empty())
    return;
  const bool is_new = this->update_info_.current_version != this->update_info_.latest_version;
  this->tell_(is_new ? update::UPDATE_STATE_AVAILABLE : update::UPDATE_STATE_NO_UPDATE);
  // An automation that installs must not repeat a failed installation without an end.
  if (!is_new || version.empty() || this->is_told_)
    return;
  this->is_told_ = true;
  this->get_update_available_trigger()->trigger(this->update_info_);
}

void DeskUpdate::perform(bool force) {
  if (this->state_ != update::UPDATE_STATE_AVAILABLE && !force)
    return;
  if (!this->desk_->install(this->file_, this->length_))
    this->publish_state();
}

void DeskUpdate::tell_(update::UpdateState state) {
  this->state_ = state;
  this->publish_state();
}

}  // namespace esphome::standing_desk

#endif
