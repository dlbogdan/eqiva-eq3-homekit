#include "eqiva/session.hpp"

#include <algorithm>
#include <cstring>

namespace eqiva {
namespace {

uint16_t readBe16(const uint8_t *p) {
  return static_cast<uint16_t>((static_cast<uint16_t>(p[0]) << 8) | p[1]);
}

}  // namespace

Session::Session(Credentials credentials) : m_credentials(std::move(credentials)) {}

std::vector<std::vector<uint8_t>> Session::open(const SessionNonce &localNonce) {
  m_localNonce = localNonce;
  m_noncesExchanged = false;
  m_connectionInfo = message::ConnectionInfo{};
  m_localCounter = 1;
  m_remoteCounter = 0;

  return framing::fragmentMessage(msg::kConnectionRequest, message::connectionRequest(m_credentials.userId, localNonce));
}

std::vector<std::vector<uint8_t>> Session::requestStatus(const DeviceTime &when) {
  return sendSecure(msg::kStatusRequest, message::statusRequest(when));
}

std::vector<std::vector<uint8_t>> Session::sendCommand(Command action) {
  return sendSecure(msg::kCommand, message::command(action));
}

std::vector<std::vector<uint8_t>> Session::setUserName(std::string_view name) {
  const uint8_t userId = m_noncesExchanged ? m_connectionInfo.userId : m_credentials.userId;
  return sendSecure(msg::kUserNameSet, message::userNameSet(userId, name));
}

std::vector<std::vector<uint8_t>> Session::pairWithCard(const AesKey &cardKey) {
  AesKey newKey{};
  if (!fillRandom(newKey.data(), newKey.size())) {
    return {};
  }
  return pairWithCard(cardKey, newKey);
}

std::vector<std::vector<uint8_t>> Session::pairWithCard(const AesKey &cardKey, const AesKey &newKey) {
  if (!m_noncesExchanged || counterExhausted()) {
    return {};
  }

  const uint8_t userId = m_connectionInfo.userId;
  const uint16_t counter = m_localCounter;

  const std::optional<std::vector<uint8_t>> encryptedKey = cryptData(
      std::span<const uint8_t>(newKey.data(), newKey.size()), msg::kPairingRequest, m_connectionInfo.remoteNonce,
      counter, cardKey);
  if (!encryptedKey.has_value()) {
    return {};
  }
  std::vector<uint8_t> paddedKey = *encryptedKey;
  paddedKey.resize(22, 0);

  std::vector<uint8_t> authInput;
  authInput.reserve(23);
  authInput.push_back(userId);
  authInput.insert(authInput.end(), newKey.begin(), newKey.end());
  authInput.resize(23, 0);
  const std::optional<AuthValue> auth =
      computeAuthenticationValue(authInput, msg::kPairingRequest, m_connectionInfo.remoteNonce, counter, cardKey);
  if (!auth.has_value()) {
    return {};
  }

  std::vector<uint8_t> body;
  body.reserve(1 + paddedKey.size() + 2 + auth->size());
  body.push_back(userId);
  body.insert(body.end(), paddedKey.begin(), paddedKey.end());
  body.push_back(static_cast<uint8_t>((counter >> 8) & 0xFFU));
  body.push_back(static_cast<uint8_t>(counter & 0xFFU));
  body.insert(body.end(), auth->begin(), auth->end());

  // Only commit the candidate key after all encryption work succeeded: a
  // crypto failure must not leave the session encrypting with an unconfirmed key.
  if (!m_haveCandidateKey) {
    m_previousCredentials = m_credentials;
  }
  m_haveCandidateKey = true;
  m_credentials.userKey = newKey;

  // PAIRING_REQUEST is not a "secure" message id, so the counter is not
  // advanced here; the next secure message reuses it, as the references do.
  return framing::fragmentMessage(msg::kPairingRequest, body);
}

std::vector<std::vector<uint8_t>> Session::closeConnection() {
  return framing::fragmentMessage(msg::kCloseConnection, std::span<const uint8_t>{});
}

std::vector<std::vector<uint8_t>> Session::acknowledgeFragment(uint8_t statusByte) {
  return framing::fragmentMessage(msg::kFragmentAck, message::fragmentAck(statusByte));
}

std::vector<std::vector<uint8_t>> Session::sendSecure(uint8_t messageId, std::span<const uint8_t> body) {
  if (!m_noncesExchanged || counterExhausted() || !m_credentials.hasUserKey) {
    return {};
  }

  const std::vector<uint8_t> padded = padSecureBody(body);
  const uint16_t counter = m_localCounter;

  const std::optional<std::vector<uint8_t>> encrypted =
      cryptData(padded, messageId, m_connectionInfo.remoteNonce, counter, m_credentials.userKey);
  if (!encrypted.has_value()) {
    return {};
  }
  const std::optional<AuthValue> auth =
      computeAuthenticationValue(padded, messageId, m_connectionInfo.remoteNonce, counter, m_credentials.userKey);
  if (!auth.has_value()) {
    return {};
  }

  std::vector<uint8_t> out;
  out.reserve(encrypted->size() + 2 + auth->size());
  out.insert(out.end(), encrypted->begin(), encrypted->end());
  out.push_back(static_cast<uint8_t>((counter >> 8) & 0xFFU));
  out.push_back(static_cast<uint8_t>(counter & 0xFFU));
  out.insert(out.end(), auth->begin(), auth->end());

  ++m_localCounter;
  return framing::fragmentMessage(messageId, out);
}

Session::Event Session::handleSecure(uint8_t messageId, std::span<const uint8_t> body) {
  Event event;
  event.messageId = messageId;

  if (!m_noncesExchanged) {
    event.kind = Event::Kind::SecurityFailure;
    event.detail = "secure message before the session was initialised";
    return event;
  }
  if (body.size() < 6) {
    event.kind = Event::Kind::SecurityFailure;
    event.detail = "secure message shorter than counter and authentication value";
    return event;
  }

  const size_t plainLen = body.size() - 6;
  const uint16_t counter = readBe16(body.data() + plainLen);
  const std::span<const uint8_t> receivedAuth(body.begin() + static_cast<ptrdiff_t>(plainLen + 2), 4);

  if (counter <= m_remoteCounter) {
    event.kind = Event::Kind::SecurityFailure;
    event.detail = "security counter did not advance";
    return event;
  }

  const std::span<const uint8_t> cipher(body.data(), plainLen);
  const std::optional<std::vector<uint8_t>> plain =
      cryptData(cipher, messageId, m_localNonce, counter, m_credentials.userKey);
  if (!plain.has_value()) {
    event.kind = Event::Kind::SecurityFailure;
    event.detail = "cryptographic operation failed";
    rejectCandidate();
    return event;
  }
  const std::optional<AuthValue> expected =
      computeAuthenticationValue(*plain, messageId, m_localNonce, counter, m_credentials.userKey);
  if (!expected.has_value()) {
    event.kind = Event::Kind::SecurityFailure;
    event.detail = "cryptographic operation failed";
    rejectCandidate();
    return event;
  }

  if (!std::equal(expected->begin(), expected->end(), receivedAuth.begin())) {
    event.kind = Event::Kind::SecurityFailure;
    event.detail = m_haveCandidateKey ? "pairing answer failed authentication" : "authentication value mismatch";
    rejectCandidate();
    return event;
  }

  switch (messageId) {
    case msg::kStatusInfo: {
      if (!message::parseStatusInfo(*plain, event.status)) {
        event.kind = Event::Kind::Unexpected;
        event.detail = "STATUS_INFO payload empty";
        return event;
      }
      m_remoteCounter = counter;  // commit only after authentication and parse
      event.kind = Event::Kind::StatusInfo;
      return event;
    }
    case msg::kAnswerWithSecurity: {
      message::parsePairAnswer(*plain, true, event.pairAnswer);
      m_remoteCounter = counter;
      if (m_haveCandidateKey) {
        m_credentials.hasUserKey = true;
        m_credentials.userId = m_connectionInfo.userId;
        m_haveCandidateKey = false;
        m_previousCredentials = Credentials{};
        event.newUserKey = m_credentials.userKey;
      }
      event.userId = m_credentials.userId;
      event.kind = Event::Kind::PairingAccepted;
      return event;
    }
    case msg::kUserInfo:
      m_remoteCounter = counter;
      event.kind = Event::Kind::UserNameAccepted;
      return event;
    default:
      event.kind = Event::Kind::Unexpected;
      event.detail = "unexpected secure message";
      return event;
  }
}

Session::Event Session::onMessage(uint8_t messageId, std::span<const uint8_t> body) {
  if (msg::isSecure(messageId)) {
    return handleSecure(messageId, body);
  }

  Event event;
  event.messageId = messageId;

  switch (messageId) {
    case msg::kConnectionRequest:
    case msg::kPairingRequest:
    case msg::kCloseConnection:
      event.kind = Event::Kind::Unexpected;
      event.detail = "lock sent a client-only message";
      return event;

    case msg::kConnectionInfo: {
      message::ConnectionInfo info{};
      if (!message::parseConnectionInfo(body, info)) {
        event.kind = Event::Kind::Unexpected;
        event.detail = "CONNECTION_INFO too short";
        return event;
      }
      m_connectionInfo = info;
      m_localCounter = 1;
      m_remoteCounter = 0;
      m_noncesExchanged = true;

      event.kind = Event::Kind::ConnectionInfo;
      event.userId = info.userId;
      if (m_credentials.hasUserKey && info.userId != m_credentials.userId) {
        event.detail = "lock returned a different user id than requested";
      }
      if (!m_credentials.hasUserKey && info.userId == 255) {
        event.detail = "lock reports no usable user slot; not registered";
      }
      return event;
    }

    case msg::kFragmentAck: {
      if (body.empty()) {
        event.kind = Event::Kind::Unexpected;
        event.detail = "FRAGMENT_ACK without a status byte";
        return event;
      }
      event.kind = Event::Kind::WriteAcknowledged;
      event.ackStatusByte = body[0];
      return event;
    }

    case msg::kStatusChangedNotification:
      event.kind = Event::Kind::StatusChanged;
      return event;

    case msg::kAnswerWithoutSecurity: {
      message::parsePairAnswer(body, false, event.pairAnswer);
      // A rejection must not leave the candidate key installed or hasUserKey
      // claiming a credential the lock just refused.
      rejectCandidate();
      event.kind = Event::Kind::PairingRejected;
      return event;
    }

    default:
      event.kind = Event::Kind::Unexpected;
      event.detail = "unhandled message";
      return event;
  }
}

void Session::rejectCandidate() {
  if (!m_haveCandidateKey) {
    return;
  }
  m_credentials = m_previousCredentials;
  m_previousCredentials = Credentials{};
  m_haveCandidateKey = false;
}

}  // namespace eqiva
