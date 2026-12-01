#include "eqiva/framing.hpp"

#include <algorithm>

namespace eqiva {

namespace framing {

uint8_t statusByte(size_t index, size_t totalFragments) {
  const uint8_t remaining = static_cast<uint8_t>(totalFragments - index - 1);
  return static_cast<uint8_t>(remaining | (index == 0 ? kFirstFlag : 0U));
}

std::vector<std::vector<uint8_t>> fragmentMessage(uint8_t messageId, std::span<const uint8_t> body) {
  std::vector<uint8_t> message;
  message.reserve(1 + body.size());
  message.push_back(messageId);
  message.insert(message.end(), body.begin(), body.end());

  if (message.size() > kMaxMessageBytes) {
    return {};
  }

  const size_t fragments = (message.size() + kMaxFragmentPayload - 1) / kMaxFragmentPayload;
  std::vector<std::vector<uint8_t>> out;
  out.reserve(fragments);
  for (size_t index = 0; index < fragments; ++index) {
    std::vector<uint8_t> fragment;
    fragment.reserve(kFragmentSize);
    fragment.push_back(statusByte(index, fragments));
    const size_t offset = index * kMaxFragmentPayload;
    const size_t chunkLen = std::min(kMaxFragmentPayload, message.size() - offset);
    fragment.insert(fragment.end(), message.begin() + static_cast<ptrdiff_t>(offset),
                    message.begin() + static_cast<ptrdiff_t>(offset + chunkLen));
    // Short trailing fragments are zero padded to a full ATT write, matching
    // the reference clients; the lock derives the message length from the
    // fragment count, so the padding stays inside the message.
    fragment.resize(kFragmentSize, 0);
    out.push_back(std::move(fragment));
  }
  return out;
}

bool needsAck(std::span<const uint8_t> fragment) {
  if (fragment.empty()) {
    return false;
  }
  return (fragment[0] & 0x7FU) != 0U;
}

}  // namespace framing

void Deframer::reset() {
  m_active = false;
  m_messageId = 0;
  m_expectedRemaining = 0;
  m_fragments = 0;
  m_data.clear();
}

Deframer::Result Deframer::feed(std::span<const uint8_t> notification) {
  Result result;

  if (notification.empty()) {
    reset();
    result.kind = Result::Kind::Invalid;
    result.detail = "empty notification";
    return result;
  }

  const uint8_t status = notification[0];
  const bool first = (status & framing::kFirstFlag) != 0U;
  const uint8_t remaining = static_cast<uint8_t>(status & 0x7FU);
  const std::span<const uint8_t> payload = notification.subspan(1);

  if (first) {
    if (m_active) {
      reset();
      result.kind = Result::Kind::Invalid;
      result.detail = "first fragment while a message is incomplete";
      return result;
    }
    if (payload.empty()) {
      reset();
      result.kind = Result::Kind::Invalid;
      result.detail = "first fragment carries no message id";
      return result;
    }
    m_active = true;
    m_messageId = payload[0];
    m_data.assign(payload.begin() + 1, payload.end());
    m_expectedRemaining = remaining;
    m_fragments = 1;
  } else {
    if (!m_active) {
      result.kind = Result::Kind::Invalid;
      result.detail = "continuation fragment without a first fragment";
      return result;
    }
    if (m_expectedRemaining == 0 || remaining != static_cast<uint8_t>(m_expectedRemaining - 1)) {
      reset();
      result.kind = Result::Kind::Invalid;
      result.detail = "fragment count mismatch";
      return result;
    }
    m_data.insert(m_data.end(), payload.begin(), payload.end());
    m_expectedRemaining = remaining;
    ++m_fragments;
  }

  if (m_data.size() > framing::kMaxMessageBytes) {
    reset();
    result.kind = Result::Kind::Invalid;
    result.detail = "message exceeds the framing limit";
    return result;
  }

  if (m_expectedRemaining != 0) {
    result.kind = Result::Kind::AckRequired;
    result.statusByte = status;
    return result;
  }

  result.kind = Result::Kind::Complete;
  result.messageId = m_messageId;
  result.data = std::move(m_data);
  reset();
  return result;
}

}  // namespace eqiva
