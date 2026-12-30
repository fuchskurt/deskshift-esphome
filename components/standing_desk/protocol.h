#pragma once

// Frames of the DeskShift protocol, see docs/protocol.md of DeskShift. This file has no
// dependency on ESPHome, so that it can be tested on a PC.

#include <cstddef>
#include <cstdint>
#include <vector>

namespace esphome::standing_desk {

static const uint8_t PROTOCOL_VERSION = 1;
static const size_t MAX_BODY = 54;

enum class RequestKind : uint8_t {
  IDENTIFY = 0x01,
  STATUS = 0x02,
  SETTINGS = 0x03,
  DIAGNOSE = 0x04,
  METRICS = 0x05,
  INCIDENT = 0x06,
  STREAM = 0x07,
  STOP = 0x10,
  ACKNOWLEDGE = 0x11,
  RENEW = 0x12,
  HOME = 0x13,
  TOWARD = 0x14,
  GO = 0x15,
  RECALL = 0x16,
  SHIFT = 0x17,
  STORE = 0x20,
  FORGET = 0x21,
  SET_RANGE = 0x22,
  SET_SENSITIVITY = 0x23,
  LOCK = 0x24,
  SET_SPEED = 0x25,
  SET_DESCENT = 0x27,
  RESTART = 0x30,
  FORGET_LESSONS = 0x32,
  RESET = 0x33,
};

enum class ReplyKind : uint8_t {
  DONE = 0x80,
  INVALID = 0x81,
  STARTED = 0x82,
  IDENTITY = 0x83,
  STATUS = 0x84,
  SETTINGS = 0x85,
  DIAGNOSIS = 0x86,
  METRICS = 0x87,
  INCIDENT = 0x88,
};

struct Packet {
  uint8_t kind;
  uint8_t tag;
  std::vector<uint8_t> content;
};

// Reads little-endian numbers. A content that is too short clears ok().
class Reader {
 public:
  explicit Reader(const std::vector<uint8_t> &bytes) : bytes_(bytes) {}
  uint8_t byte() {
    if (this->place_ >= this->bytes_.size()) {
      this->ok_ = false;
      return 0;
    }
    return this->bytes_[this->place_++];
  }
  uint16_t word() {
    const uint16_t low = this->byte();
    return low | static_cast<uint16_t>(this->byte() << 8);
  }
  int16_t signed_word() { return static_cast<int16_t>(this->word()); }
  uint32_t number() {
    const uint32_t low = this->word();
    return low | (static_cast<uint32_t>(this->word()) << 16);
  }
  bool ok() const { return this->ok_; }

 protected:
  const std::vector<uint8_t> &bytes_;
  size_t place_{0};
  bool ok_{true};
};

inline uint32_t crc32(const uint8_t *data, size_t length) {
  uint32_t crc = 0xFFFFFFFF;
  for (size_t i = 0; i < length; i++) {
    crc ^= data[i];
    for (int bit = 0; bit < 8; bit++)
      crc = (crc >> 1) ^ ((crc & 1) ? 0xEDB88320 : 0);
  }
  return ~crc;
}

inline std::vector<uint8_t> encode_frame(const Packet &packet) {
  std::vector<uint8_t> body{packet.kind, packet.tag};
  body.insert(body.end(), packet.content.begin(), packet.content.end());
  const uint32_t crc = crc32(body.data(), body.size());
  for (int shift = 0; shift < 32; shift += 8)
    body.push_back(static_cast<uint8_t>(crc >> shift));

  // The first zero ends what noise has begun. The body is shorter than the
  // longest run without a zero.
  std::vector<uint8_t> frame{0, 1};
  size_t code = 1;
  for (const uint8_t byte : body) {
    if (byte == 0) {
      code = frame.size();
      frame.push_back(1);
    } else {
      frame.push_back(byte);
      frame[code]++;
    }
  }
  frame.push_back(0);
  return frame;
}

// Collects the bytes of the serial port into packets.
class Parser {
 public:
  // Returns whether `byte` completes a packet, which is then in `packet`.
  bool receive(uint8_t byte, Packet &packet) {
    if (byte != 0) {
      if (this->raw_.size() <= MAX_BODY)
        this->raw_.push_back(byte);
      else
        this->is_skipping_ = true;
      return false;
    }
    const bool is_whole = !this->is_skipping_ && this->is_synced_ && !this->raw_.empty() && this->decode_(packet);
    if (!is_whole && this->is_synced_ && !this->raw_.empty())
      this->damaged_++;
    this->raw_.clear();
    this->is_skipping_ = false;
    this->is_synced_ = true;
    return is_whole;
  }
  uint32_t damaged() const { return this->damaged_; }

 protected:
  bool decode_(Packet &packet) {
    std::vector<uint8_t> body;
    size_t place = 0;
    while (place < this->raw_.size()) {
      const size_t end = place + this->raw_[place];
      if (end > this->raw_.size())
        return false;
      for (place++; place < end; place++)
        body.push_back(this->raw_[place]);
      if (place < this->raw_.size())
        body.push_back(0);
    }
    if (body.size() < 6)
      return false;
    const size_t length = body.size() - 4;
    uint32_t crc = 0;
    for (size_t i = 0; i < 4; i++)
      crc |= static_cast<uint32_t>(body[length + i]) << (8 * i);
    if (crc != crc32(body.data(), length))
      return false;
    packet.kind = body[0];
    packet.tag = body[1];
    packet.content.assign(body.begin() + 2, body.begin() + length);
    return true;
  }

  std::vector<uint8_t> raw_;
  bool is_synced_{false};
  bool is_skipping_{false};
  uint32_t damaged_{0};
};

}  // namespace esphome::standing_desk
