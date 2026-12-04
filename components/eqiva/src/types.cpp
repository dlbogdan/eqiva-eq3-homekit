#include "eqiva/types.hpp"

namespace eqiva {

namespace msg {

const char *name(uint8_t id) {
  switch (id) {
    case kAnswerWithSecurity:
      return "ANSWER_WITH_SECURITY";
    case kAnswerWithoutSecurity:
      return "ANSWER_WITHOUT_SECURITY";
    case kCloseConnection:
      return "CLOSE_CONNECTION";
    case kCommand:
      return "COMMAND";
    case kConnectionInfo:
      return "CONNECTION_INFO";
    case kConnectionRequest:
      return "CONNECTION_REQUEST";
    case kFragmentAck:
      return "FRAGMENT_ACK";
    case kMountOptionsSet:
      return "MOUNT_OPTIONS_SET";
    case kPairingRequest:
      return "PAIRING_REQUEST";
    case kStatusChangedNotification:
      return "STATUS_CHANGED_NOTIFICATION";
    case kStatusInfo:
      return "STATUS_INFO";
    case kStatusRequest:
      return "STATUS_REQUEST";
    case kUserInfo:
      return "USER_INFO";
    case kUserNameSet:
      return "USER_NAME_SET";
    default:
      return "UNKNOWN_MESSAGE";
  }
}

}  // namespace msg

const char *statusName(LockStatus status) {
  switch (status) {
    case LockStatus::Moving:
      return "MOVING";
    case LockStatus::Unlocked:
      return "UNLOCKED";
    case LockStatus::Locked:
      return "LOCKED";
    case LockStatus::Opened:
      return "OPENED";
    case LockStatus::Unknown:
    default:
      return "UNKNOWN";
  }
}

const char *commandName(Command command) {
  switch (command) {
    case Command::Lock:
      return "LOCK";
    case Command::Unlock:
      return "UNLOCK";
    case Command::Open:
      return "OPEN";
    default:
      return "INVALID_COMMAND";
  }
}

const char *stageName(Stage stage) {
  switch (stage) {
    case Stage::Radio:
      return "radio";
    case Stage::Scan:
      return "scan";
    case Stage::Connect:
      return "connect";
    case Stage::Discover:
      return "discover";
    case Stage::Subscribe:
      return "subscribe";
    case Stage::SessionInit:
      return "session-init";
    case Stage::Write:
      return "write";
    case Stage::Response:
      return "response";
    case Stage::Command:
      return "command";
    case Stage::Close:
      return "close";
    case Stage::Disconnect:
      return "disconnect";
    case Stage::Local:
      return "local";
    case Stage::None:
    default:
      return "none";
  }
}

const char *errorName(ErrorCode error) {
  switch (error) {
    case ErrorCode::None:
      return "ok";
    case ErrorCode::RadioUnavailable:
      return "radio-unavailable";
    case ErrorCode::NoResources:
      return "no-resources";
    case ErrorCode::PeerNotFound:
      return "peer-not-found";
    case ErrorCode::ConnectFailed:
      return "connect-failed";
    case ErrorCode::LinkBusy:
      return "link-busy";
    case ErrorCode::LinkLost:
      return "link-lost";
    case ErrorCode::ServiceNotFound:
      return "service-not-found";
    case ErrorCode::CharacteristicNotFound:
      return "characteristic-not-found";
    case ErrorCode::SubscribeFailed:
      return "subscribe-failed";
    case ErrorCode::WriteFailed:
      return "write-failed";
    case ErrorCode::SessionRejected:
      return "session-rejected";
    case ErrorCode::SecurityReplay:
      return "security-counter-replay";
    case ErrorCode::AuthenticationFailed:
      return "authentication-failed";
    case ErrorCode::UnexpectedMessage:
      return "unexpected-message";
    case ErrorCode::Protocol:
      return "protocol-error";
    case ErrorCode::NotRegistered:
      return "not-registered";
    case ErrorCode::BadCredential:
      return "bad-credential";
    case ErrorCode::PairingModeExpired:
      return "pairing-mode-expired";
    case ErrorCode::PairingRejected:
      return "pairing-rejected";
    case ErrorCode::NoFreeSlot:
      return "no-free-user-slot";
    case ErrorCode::Timeout:
      return "timeout";
    case ErrorCode::Busy:
      return "busy";
    case ErrorCode::Expired:
      return "command-expired";
    case ErrorCode::LocalAbort:
      return "local-abort";
    case ErrorCode::InvalidArgument:
      return "invalid-argument";
    case ErrorCode::ActuationFailed:
      return "actuation-failed";
    default:
      return "unknown-error";
  }
}

}  // namespace eqiva
