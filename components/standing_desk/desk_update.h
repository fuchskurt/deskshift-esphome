#pragma once

#include "esphome/core/defines.h"
#ifdef USE_UPDATE

#include "standing_desk.h"

#include "esphome/components/update/update_entity.h"
#include "esphome/core/component.h"

namespace esphome::standing_desk {

// Offers the firmware that is stored in the ESP, and installs it by the loader of the desk.
class DeskUpdate : public update::UpdateEntity, public Component {
 public:
  void set_desk(StandingDesk *desk) { this->desk_ = desk; }
  // File that `cargo binary` of DeskShift makes.
  void set_file(const uint8_t *file, size_t length) {
    this->file_ = file;
    this->length_ = length;
  }
  void set_version(const char *version) { this->version_ = version; }

  void setup() override;
  void loop() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::LATE; }

  void perform(bool force) override;
  void check() override;

 protected:
  void tell_(update::UpdateState state);

  StandingDesk *desk_{nullptr};
  const uint8_t *file_{nullptr};
  const char *version_{""};
  size_t length_{0};
  uint32_t heard_{0};  // time of the last sign of the desk
  uint32_t since_{0};
  uint8_t repairs_{0};
  bool is_told_{false};     // on_update_available
  bool is_waiting_{false};  // for the version after an installation
};

}  // namespace esphome::standing_desk

#endif
