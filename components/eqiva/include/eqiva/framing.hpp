#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "eqiva/types.hpp"

namespace eqiva {

/**
 * @brief GATT fragment framing for EQIVA messages.
 *
 * A message is split into fragments of at most 15 payload bytes. The status
 * byte carries the number of fragments that still follow in bits 0..6 and the
 * "first fragment" flag in bit 7. A multi-fragment exchange is paced by the
 * peer: after every non-final fragment the peer answers with a FRAGMENT_ACK
 * whose single data byte repeats the status byte of the fragment it accepted.
 *
 * Received notifications are consumed at their actual ATT length. That matters:
 * a fully padded multi-fragment secure message is always an exact multiple of
 * 15 payload bytes, while a short unsecured message is delivered with trailing
 * padding we must not treat as message content.
 */
namespace framing {

inline constexpr size_t kMaxFragmentPayload = 15;
inline constexpr size_t kFragmentSize = kMaxFragmentPayload + 1;
inline constexpr size_t kMaxMessageBytes = 255;

inline constexpr uint8_t kFirstFlag = 0x80U;

/** @return Status byte for fragment @p index of a @p totalFragments message. */
uint8_t statusByte(size_t index, size_t totalFragments);

/**
 * @brief Split one message into ATT writes.
 *
 * @param messageId Message type identifier, the first payload byte of the message.
 * @param body Message body, without the identifier.
 * @return One entry per fragment, each exactly kFragmentSize bytes, in send order.
 *         Empty when the message exceeds kMaxMessageBytes.
 */
std::vector<std::vector<uint8_t>> fragmentMessage(uint8_t messageId, std::span<const uint8_t> body);

/** @return True when @p index of a written fragment needs a FRAGMENT_ACK. */
bool needsAck(std::span<const uint8_t> fragment);

}  // namespace framing

/**
 * @brief Reassembles messages from notifications and reports the acknowledgement
 *        the peer expects for intermediate fragments.
 *
 * A single instance is per BLE connection, never per message: a stale instance
 * would splice fragments of two sessions together.
 */
class Deframer {
public:
  struct Result {
    enum class Kind : uint8_t {
      Incomplete,   ///< More fragments expected
      AckRequired,  ///< Peer expects a FRAGMENT_ACK for @p statusByte
      Complete,     ///< @p messageId and @p data are a whole message body
      Invalid,      ///< Framing violated; the instance was reset
    };

    Kind kind = Kind::Incomplete;
    uint8_t statusByte = 0;
    uint8_t messageId = 0;
    std::vector<uint8_t> data;
    std::string detail;
  };

  void reset();

  /** Feed one notification; @p notification is the raw characteristic value. */
  Result feed(std::span<const uint8_t> notification);

  /** @return Fragments accumulated for the message currently in flight. */
  size_t pendingFragments() const {
    return m_fragments;
  }

  bool active() const {
    return m_active;
  }

private:
  bool m_active = false;
  uint8_t m_messageId = 0;
  uint8_t m_expectedRemaining = 0;
  size_t m_fragments = 0;
  std::vector<uint8_t> m_data;
};

}  // namespace eqiva
