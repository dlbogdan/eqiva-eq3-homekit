#include "eqiva/message.hpp"

#include <algorithm>
#include <cstring>

namespace eqiva {
namespace message {
namespace {

/** Read one byte, treating a short body as zero padded like the references do. */
uint8_t at(std::span<const uint8_t> body, size_t index) {
  return index < body.size() ? body[index] : 0U;
}

}  // namespace

std::vector<uint8_t> connectionRequest(uint8_t userId, const SessionNonce &localNonce) {
  std::vector<uint8_t> body;
  body.reserve(1 + localNonce.size());
  body.push_back(userId);
  body.insert(body.end(), localNonce.begin(), localNonce.end());
  return body;
}

bool parseConnectionInfo(std::span<const uint8_t> body, ConnectionInfo &out) {
  if (body.size() < 9) {
    return false;
  }
  out.userId = body[0];
  std::memcpy(out.remoteNonce.data(), body.data() + 1, out.remoteNonce.size());
  out.bootloaderVersion = at(body, 10);
  out.applicationVersion = at(body, 11);
  return true;
}

std::vector<uint8_t> statusRequest(const DeviceTime &when) {
  return {when.year, when.month, when.day, when.hour, when.minute, when.second};
}

bool parseStatusInfo(std::span<const uint8_t> body, StatusInfo &out) {
  if (body.empty()) {
    return false;
  }

  out = StatusInfo{};
  out.rawLen = std::min(body.size(), StatusInfo::kMaxRawLen);
  std::copy_n(body.begin(), static_cast<ptrdiff_t>(out.rawLen), out.raw.begin());

  const uint8_t b0 = at(body, 0);
  const uint8_t b1 = at(body, 1);
  const uint8_t b2 = at(body, 2);

  out.userRightType = static_cast<uint8_t>((b0 & 0x30U) >> 4);
  out.batteryLow = (b1 & 0x80U) != 0U;
  out.pairingAllowed = (b1 & 0x01U) != 0U;

  switch (static_cast<uint8_t>(b2 & 0x07U)) {
    case 1:
      out.status = LockStatus::Moving;
      break;
    case 2:
      out.status = LockStatus::Unlocked;
      break;
    case 3:
      out.status = LockStatus::Locked;
      break;
    case 4:
      out.status = LockStatus::Opened;
      break;
    default:
      out.status = LockStatus::Unknown;
      break;
  }

  out.unknownBits = (static_cast<uint32_t>(b0 & ~0x30U)) | (static_cast<uint32_t>(b1 & ~0x81U) << 8) |
                    (static_cast<uint32_t>(b2 & ~0x07U) << 16);
  return true;
}

std::vector<uint8_t> command(Command action) {
  return {static_cast<uint8_t>(action)};
}

std::vector<uint8_t> fragmentAck(uint8_t statusByte) {
  return {statusByte};
}

std::vector<uint8_t> userNameSet(uint8_t userId, std::string_view name) {
  std::vector<uint8_t> body;
  body.reserve(1 + kUserNameLen);
  body.push_back(userId);
  const size_t copyLen = std::min(name.size(), kUserNameLen);
  body.insert(body.end(), name.begin(), name.begin() + static_cast<ptrdiff_t>(copyLen));
  body.resize(1 + kUserNameLen, 0);
  return body;
}

bool parsePairAnswer(std::span<const uint8_t> body, bool withSecurity, PairAnswer &out) {
  out = PairAnswer{};
  out.withSecurity = withSecurity;
  out.accepted = withSecurity;
  out.rawFirstByte = at(body, 0);
  out.bit7Clear = (out.rawFirstByte & 0x80U) == 0U;
  out.bit7ClearAndBit0Set = (out.rawFirstByte & 0x81U) == 0x01U;
  return true;
}

}  // namespace message
}  // namespace eqiva
