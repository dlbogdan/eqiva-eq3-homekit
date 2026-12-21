// Host verification of the EQIVA protocol layer.
//
// Expectations come from test/host/gen_vectors.mjs, which transcribes the
// arithmetic of the ISC-licensed keyble reference. Nothing here reuses the
// firmware's own reasoning to produce expected bytes.

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <future>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "HomeKeyOutcome.hpp"
#include "IssuerSync.hpp"
#include "PairingSlots.hpp"
#include "EqivaCalibration.hpp"
#include "EqivaFollowUp.hpp"
#include "EqivaRequests.hpp"
#include "SetupFinish.hpp"
#include "WifiLossRecovery.hpp"
#include "eqiva/crypto.hpp"
#include "eqiva/framing.hpp"
#include "eqiva/gap.hpp"
#include "eqiva/key_card.hpp"
#include "eqiva/message.hpp"
#include "eqiva/motion.hpp"
#include "eqiva/session.hpp"
#include "vectors.hpp"

using namespace eqiva;

namespace {

int g_failures = 0;
int g_checks = 0;

void check(bool ok, const char *expr, const char *file, int line) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    std::printf("FAIL  %s:%d  %s\n", file, line, expr);
  }
}

#define CHECK(expr) check(static_cast<bool>(expr), #expr, __FILE__, __LINE__)

std::string hex(std::span<const uint8_t> bytes) {
  static const char *kHex = "0123456789abcdef";
  std::string out;
  for (uint8_t byte : bytes) {
    out.push_back(kHex[byte >> 4]);
    out.push_back(kHex[byte & 0x0FU]);
  }
  return out;
}

bool bytesEqual(std::span<const uint8_t> got, const uint8_t *expected, size_t len) {
  if (got.size() != len) {
    return false;
  }
  for (size_t i = 0; i < len; ++i) {
    if (got[i] != expected[i]) {
      return false;
    }
  }
  return true;
}

void checkBytes(std::span<const uint8_t> got, const uint8_t *expected, size_t len, const char *what, const char *file,
                int line) {
  ++g_checks;
  if (!bytesEqual(got, expected, len)) {
    ++g_failures;
    std::printf("FAIL  %s:%d  %s\n        expected %s\n        got      %s\n", file, line, what,
                hex(std::span<const uint8_t>(expected, len)).c_str(), hex(got).c_str());
  }
}

#define CHECK_BYTES(got, expected, len, what) checkBytes((got), (expected), (len), (what), __FILE__, __LINE__)

std::vector<uint8_t> spanOf(const uint8_t *data, size_t len) {
  return std::vector<uint8_t>(data, data + len);
}

/** Short literal bodies; a std::span cannot be built from a braced list. */
std::vector<uint8_t> v(std::initializer_list<int> bytes) {
  std::vector<uint8_t> out;
  out.reserve(bytes.size());
  for (int byte : bytes) {
    out.push_back(static_cast<uint8_t>(byte));
  }
  return out;
}

/** Concatenate framed fragments exactly as they would hit the wire. */
std::vector<uint8_t> wireOf(const std::vector<std::vector<uint8_t>> &fragments) {
  std::vector<uint8_t> out;
  for (const auto &fragment : fragments) {
    out.insert(out.end(), fragment.begin(), fragment.end());
  }
  return out;
}

/** Recover [messageId, body...] from framed fragments. */
std::vector<uint8_t> messageOf(const std::vector<std::vector<uint8_t>> &fragments) {
  std::vector<uint8_t> out;
  for (const auto &fragment : fragments) {
    out.insert(out.end(), fragment.begin() + 1, fragment.end());
  }
  return out;
}

void testAesKnownAnswer() {
  // FIPS-197 appendix C.1, AES-128.
  const std::vector<uint8_t> keyBytes = {0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07,
                                         0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f};
  const uint8_t plain[16] = {0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77,
                             0x88, 0x99, 0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xff};
  const uint8_t expected[16] = {0x69, 0xc4, 0xe0, 0xd8, 0x6a, 0x7b, 0x04, 0x30,
                                0xd8, 0xcd, 0xb7, 0x80, 0x70, 0xb4, 0xc5, 0x5a};
  AesKey key{};
  std::copy(keyBytes.begin(), keyBytes.end(), key.begin());
  uint8_t out[16] = {};
  CHECK(aesEncryptBlock(key, plain, out));
  CHECK_BYTES(std::span<const uint8_t>(out, 16), expected, 16, "AES-128 FIPS-197 C.1 block");
}

void testCryptoVectors() {
  for (const auto &c : testvectors::kCrypto) {
    const AesKey key = [] (const uint8_t* p) { AesKey k{}; std::copy(p, p + 16, k.begin()); return k; }(c.key);
    const SessionNonce nonce = [] (const uint8_t* p) { SessionNonce n{}; std::copy(p, p + 8, n.begin()); return n; }(c.nonce);

    const std::vector<uint8_t> nonceOut = computeNonce(c.messageId, nonce, c.counter);
    CHECK_BYTES(nonceOut, c.nonceOut, c.nonceOutLen, "computeNonce");

    const std::vector<uint8_t> padded = padSecureBody(spanOf(c.input, c.inputLen));
    CHECK(padded.size() == c.paddedLen);

    const auto encrypted = cryptData(padded, c.messageId, nonce, c.counter, key);
    CHECK(encrypted.has_value());
    if (!encrypted) continue;
    CHECK_BYTES(*encrypted, c.cryptOut, c.cryptOutLen, "cryptData");

    const auto auth = computeAuthenticationValue(padded, c.messageId, nonce, c.counter, key);
    CHECK(auth.has_value());
    if (!auth) continue;
    CHECK_BYTES(std::span<const uint8_t>(auth->data(), auth->size()), c.authOut, 4, "computeAuthenticationValue");

    // Encryption is its own inverse for this keystream construction.
    const auto decrypted = cryptData(*encrypted, c.messageId, nonce, c.counter, key);
    CHECK(decrypted.has_value() && *decrypted == padded);
  }
}

void testPadLengthClasses() {
  const std::pair<size_t, size_t> cases[] = {{0, 8}, {1, 8}, {8, 8}, {9, 23}, {23, 23}, {24, 38}, {38, 38}};
  for (const auto &[len, expected] : cases) {
    CHECK(padSecureBody(std::vector<uint8_t>(len)).size() == expected);
    CHECK(isSecureBodyLength(expected));
  }
  CHECK(!isSecureBodyLength(9));
  CHECK(!isSecureBodyLength(7));
}

void testFramingVectors() {
  for (const auto &c : testvectors::kFragments) {
    const std::vector<std::vector<uint8_t>> fragments = framing::fragmentMessage(c.messageId, spanOf(c.body, c.bodyLen));
    CHECK(fragments.size() == c.fragmentCount);
    CHECK_BYTES(wireOf(fragments), c.flat, c.flatLen, c.label);
    for (const auto &fragment : fragments) {
      CHECK(fragment.size() == framing::kFragmentSize);
    }
  }
}

void testFramingRules() {
  CHECK(framing::statusByte(0, 3) == 0x82);
  CHECK(framing::statusByte(1, 3) == 0x01);
  CHECK(framing::statusByte(2, 3) == 0x00);

  const auto fragments = framing::fragmentMessage(msg::kUserNameSet, std::vector<uint8_t>(29, 0x5a));
  CHECK(fragments.size() == 2);
  CHECK(framing::needsAck(fragments[0]));
  CHECK(!framing::needsAck(fragments[1]));
}

void testDeframer() {
  Deframer deframer;

  // A two-fragment message must ask for an ack on the first fragment and
  // reassemble exactly the payload bytes of both.
  const std::vector<uint8_t> first = {0x81, 0x90, 0xaa, 0xbb};
  const std::vector<uint8_t> second = {0x00, 0xcc, 0xdd};
  auto r1 = deframer.feed(first);
  CHECK(r1.kind == Deframer::Result::Kind::AckRequired);
  CHECK(r1.statusByte == 0x81);
  auto r2 = deframer.feed(second);
  CHECK(r2.kind == Deframer::Result::Kind::Complete);
  CHECK(r2.messageId == 0x90);
  const std::vector<uint8_t> expectedData = {0xaa, 0xbb, 0xcc, 0xdd};
  CHECK(r2.data == expectedData);
  CHECK(!deframer.active());

  // Continuation without a start, and a wrong remaining count, are framing
  // errors and must not corrupt the next message.
  auto bad = deframer.feed(second);
  CHECK(bad.kind == Deframer::Result::Kind::Invalid);
  deframer.feed(first);
  bad = deframer.feed(v({0x05, 0x00}));
  CHECK(bad.kind == Deframer::Result::Kind::Invalid);
  CHECK(!deframer.active());

  // A first fragment while another message is incomplete resets state; the
  // stale buffer must never be spliced into the new message.
  deframer.feed(v({0x82, 0x83, 0x01, 0x02}));
  auto restart = deframer.feed(v({0x81, 0x83, 0x03}));
  CHECK(restart.kind == Deframer::Result::Kind::Invalid);
  CHECK(!deframer.active());
}

Session sessionFor(const uint8_t *key, uint8_t clientUserId, bool hasKey, uint8_t assignedUserId,
                   const uint8_t *remoteNonce) {
  Credentials credentials;
  std::copy(key, key + 16, credentials.userKey.begin());
  credentials.userId = clientUserId;
  credentials.hasUserKey = hasKey;
  Session session(credentials);
  SessionNonce localNonce{};
  std::copy(testvectors::kLocalNonce, testvectors::kLocalNonce + 8, localNonce.begin());
  session.open(localNonce);

  std::vector<uint8_t> connectionInfo;
  connectionInfo.push_back(assignedUserId);
  connectionInfo.insert(connectionInfo.end(), remoteNonce, remoteNonce + 8);
  connectionInfo.insert(connectionInfo.end(), {0x00, 0x01, 0x07});
  const auto event = session.onMessage(msg::kConnectionInfo, connectionInfo);
  CHECK(event.kind == Session::Event::Kind::ConnectionInfo);
  return session;
}

void testSecureWireVectors() {
  for (const auto &c : testvectors::kSecure) {
    Session session = sessionFor(c.key, 1, true, 1, c.nonce);

    std::vector<std::vector<uint8_t>> fragments;
    if (c.messageId == msg::kStatusRequest) {
      fragments = session.requestStatus(DeviceTime{0x19, 0x0b, 0x01, 0x12, 0x34, 0x56});
    } else if (c.messageId == msg::kCommand) {
      fragments = session.sendCommand(c.plain[0] == 0 ? Command::Lock : Command::Unlock);
    } else if (c.messageId == msg::kUserNameSet) {
      fragments = session.setUserName("ESP_HOMEKIT");
    }
    CHECK(!fragments.empty());

    const std::vector<uint8_t> message = messageOf(fragments);
    CHECK(message.size() == 1 + c.wireLen);
    CHECK(message.empty() || message[0] == c.messageId);
    if (message.size() == 1 + c.wireLen) {
      const std::span<const uint8_t> body(message.begin() + 1, message.end());
      CHECK_BYTES(body, c.wire, c.wireLen, c.label);
    }
    CHECK(session.localCounter() == 2);
  }
}

void testPairingVector() {
  const auto &p = testvectors::kPairing;
  Session session = sessionFor(testvectors::kUserKey, 255, false, 1, p.remoteNonce);
  CHECK(session.assignedUserId() == 1);

  AesKey cardKey{};
  AesKey newKey{};
  std::copy(p.cardKey, p.cardKey + 16, cardKey.begin());
  std::copy(p.newKey, p.newKey + 16, newKey.begin());

  const std::vector<std::vector<uint8_t>> fragments = session.pairWithCard(cardKey, newKey);
  CHECK(fragments.size() == p.fragmentCount);
  CHECK_BYTES(wireOf(fragments), p.flat, p.flatLen, "PAIRING_REQUEST framing");
  // PAIRING_REQUEST is not a secure message id, so it must not consume a
  // security counter; the next secure message reuses it.
  CHECK(session.localCounter() == 1);
}

void testTranscripts() {
  for (const auto &t : testvectors::kTranscripts) {
    Credentials credentials;
    std::copy(testvectors::kUserKey, testvectors::kUserKey + 16, credentials.userKey.begin());
    credentials.userId = t.clientUserId;
    credentials.hasUserKey = t.clientHasUserKey != 0;
    Session session(credentials);

    SessionNonce localNonce{};
    std::copy(testvectors::kLocalNonce, testvectors::kLocalNonce + 8, localNonce.begin());
    session.open(localNonce);

    Deframer deframer;
    std::vector<Session::Event> events;
    size_t offset = 0;
    for (size_t index = 0; index < t.fragmentCount; ++index) {
      const size_t length = t.fragmentLengths[index];
      const std::span<const uint8_t> notification(t.notifications + offset, length);
      offset += length;

      const auto result = deframer.feed(notification);
      if (result.kind == Deframer::Result::Kind::AckRequired) {
        CHECK(!session.acknowledgeFragment(result.statusByte).empty());
        continue;
      }
      if (result.kind != Deframer::Result::Kind::Complete) {
        check(false, result.detail.empty() ? "deframer failed" : result.detail.c_str(), __FILE__, __LINE__);
        break;
      }
      events.push_back(session.onMessage(result.messageId, result.data));

      if (t.clientPairs != 0 && result.messageId == msg::kConnectionInfo) {
        AesKey cardKey{};
        AesKey newKey{};
        std::copy(testvectors::kCardKey, testvectors::kCardKey + 16, cardKey.begin());
        std::copy(testvectors::kNewUserKey, testvectors::kNewUserKey + 16, newKey.begin());
        CHECK_BYTES(wireOf(session.pairWithCard(cardKey, newKey)), testvectors::kPairing.flat,
                    testvectors::kPairing.flatLen, "transcript PAIRING_REQUEST framing");
      }
    }

    CHECK(offset == t.notificationsLen);
    if (events.size() != t.expectCount) {
      std::printf("FAIL  transcript %s produced %zu events, expected %zu\n", t.label, events.size(), t.expectCount);
      ++g_failures;
      continue;
    }
    for (size_t index = 0; index < t.expectCount; ++index) {
      if (static_cast<uint8_t>(events[index].kind) != t.expectKinds[index]) {
        std::printf("FAIL  transcript %s event %zu kind %d expected %d (%s)\n", t.label, index,
                    static_cast<int>(events[index].kind), t.expectKinds[index], events[index].detail.c_str());
        ++g_failures;
      }
      if (t.expectStatus[index] != 0 && static_cast<uint8_t>(events[index].status.status) != t.expectStatus[index]) {
        std::printf("FAIL  transcript %s event %zu status %d expected %d\n", t.label, index,
                    static_cast<int>(events[index].status.status), t.expectStatus[index]);
        ++g_failures;
      }
      ++g_checks;
    }

    if (t.clientPairs != 0) {
      // Registration is only durable once the lock answered with security.
      CHECK(session.credentials().hasUserKey);
      CHECK(session.credentials().userId == 1);
      CHECK(std::equal(session.credentials().userKey.begin(), session.credentials().userKey.end(),
                       testvectors::kNewUserKey));
    }
  }
}

void testStatusDecoding() {
  // Locked, battery low, pairing not allowed, user right 3.
  StatusInfo status{};
  CHECK(message::parseStatusInfo(v({0x30, 0x81, 0x03}), status));
  CHECK(status.status == LockStatus::Locked);
  CHECK(status.batteryLow);
  CHECK(status.pairingAllowed);
  CHECK(status.userRightType == 3);

  // Moving, no battery flag, pairing mode open.
  CHECK(message::parseStatusInfo(v({0x00, 0x01, 0x01}), status));
  CHECK(status.status == LockStatus::Moving);
  CHECK(!status.batteryLow);
  CHECK(status.pairingAllowed);

  // A firmware that sets bits nobody has documented must still decode.
  CHECK(message::parseStatusInfo(v({0xFF, 0xFE, 0xC3, 0x00, 0x05}), status));
  CHECK(status.status == LockStatus::Locked);
  CHECK(status.batteryLow);
  CHECK(status.unknownBits != 0);

  // A status value outside 0..4 stays unknown rather than being guessed.
  CHECK(message::parseStatusInfo(v({0x00, 0x00, 0x07}), status));
  CHECK(status.status == LockStatus::Unknown);

  CHECK(!message::parseStatusInfo(std::span<const uint8_t>{}, status));
}

void testKeyCardParsing() {
  auto full = parseKeyCard("M0123456789ABK0123456789ABCDEF0123456789ABCDEFNEQ1234567");
  CHECK(full.ok);
  CHECK(full.format == KeyCardFormat::FullPayload);
  CHECK(full.card.hasAddress && full.card.hasCardKey && full.card.hasSerial);
  // The reference README prints "01:23:56:..." for this payload, but the
  // reference parser pairs the hex digits: 01:23:45:67:89:ab. The parser wins.
  const uint8_t expectedAddress[6] = {0x01, 0x23, 0x45, 0x67, 0x89, 0xab};
  CHECK_BYTES(full.card.address, expectedAddress, 6, "key card address");
  CHECK(full.card.serial == "NEQ1234567");
  CHECK(formatAddress(full.card.address) == "01:23:45:67:89:ab");
  CHECK(hexLower(full.card.cardKey) == "0123456789abcdef0123456789abcdef");

  auto spaced = parseKeyCard(" M0123456789AB K-0123456789ABCDEF0123456789ABCDEF NEQ1234567\n");
  CHECK(spaced.ok);
  CHECK(spaced.card.hasCardKey);

  auto bare = parseKeyCard("0123456789ABCDEF0123456789ABCDEF");
  CHECK(bare.ok);
  CHECK(bare.format == KeyCardFormat::CardKeyOnly);
  CHECK(!bare.card.hasAddress);

  auto kPrefixed = parseKeyCard("K0123456789ABCDEF0123456789ABCDEF");
  CHECK(kPrefixed.ok);
  CHECK(kPrefixed.format == KeyCardFormat::CardKeyOnly);

  CHECK(!parseKeyCard("").ok);
  CHECK(!parseKeyCard("1234").ok);
  auto shortSerial = parseKeyCard("M0123456789ABK0123456789ABCDEF0123456789ABCDEFNEQ123456");
  CHECK(!shortSerial.ok);
  auto badKey = parseKeyCard("M0123456789ABK0123456789ABCDEF0123456789ABCDEGNEQ1234567");
  CHECK(!badKey.ok);
}

void testSessionGuards() {
  Credentials credentials;
  std::copy(testvectors::kUserKey, testvectors::kUserKey + 16, credentials.userKey.begin());
  credentials.userId = 1;
  credentials.hasUserKey = true;
  Session session(credentials);

  // Nothing may be encrypted before the session is initialised.
  CHECK(session.requestStatus(DeviceTime{}).empty());
  CHECK(session.sendCommand(Command::Lock).empty());
  AesKey cardKey{};
  std::copy(testvectors::kCardKey, testvectors::kCardKey + 16, cardKey.begin());
  CHECK(session.pairWithCard(cardKey).empty());

  auto stray = session.onMessage(msg::kStatusInfo, std::vector<uint8_t>(14, 0x11));
  CHECK(stray.kind == Session::Event::Kind::SecurityFailure);

  SessionNonce localNonce{};
  std::copy(testvectors::kLocalNonce, testvectors::kLocalNonce + 8, localNonce.begin());
  session.open(localNonce);
  CHECK(!session.noncesExchanged());

  std::vector<uint8_t> connectionInfo;
  connectionInfo.push_back(1);
  connectionInfo.insert(connectionInfo.end(), testvectors::kLocalNonce, testvectors::kLocalNonce + 8);
  auto event = session.onMessage(msg::kConnectionInfo, connectionInfo);
  CHECK(event.kind == Session::Event::Kind::ConnectionInfo);
  CHECK(session.noncesExchanged());

  // A client-only message coming back from the lock is evidence of a broken
  // peer, not a state we should absorb silently.
  CHECK(session.onMessage(msg::kConnectionRequest, std::vector<uint8_t>(9, 0)).kind == Session::Event::Kind::Unexpected);

  CHECK(!session.sendCommand(Command::Unlock).empty());
  CHECK(session.localCounter() == 2);

  // Failed authentication must not consume the remote security counter: the
  // valid message with the same counter is still accepted afterwards, while a
  // replay of an already-accepted counter is still rejected.
  {
    Session auth = sessionFor(testvectors::kUserKey, 1, true, 1, testvectors::kSecure[0].nonce);
    const auto &frag = testvectors::kFragments[3];  // status-info-from-lock
    std::vector<uint8_t> validBody(frag.body, frag.body + frag.bodyLen);
    std::vector<uint8_t> badBody = validBody;
    badBody.back() ^= 0x01;

    const auto bad = auth.onMessage(frag.messageId, badBody);
    CHECK(bad.kind == Session::Event::Kind::SecurityFailure);
    CHECK(auth.remoteCounter() == 0);

    const auto good = auth.onMessage(frag.messageId, validBody);
    CHECK(good.kind == Session::Event::Kind::StatusInfo);
    CHECK(auth.remoteCounter() == 1);

    const auto replay = auth.onMessage(frag.messageId, validBody);
    CHECK(replay.kind == Session::Event::Kind::SecurityFailure);
  }

  // Pairing rejection clears the candidate; an unregistered session stays
  // unusable, and a previously registered session keeps its old key.
  {
    AesKey newKey{};
    std::copy(testvectors::kNewUserKey, testvectors::kNewUserKey + 16, newKey.begin());

    Session fresh = sessionFor(testvectors::kUserKey, 255, false, 1, testvectors::kPairing.remoteNonce);
    CHECK(!fresh.pairWithCard(cardKey, newKey).empty());
    const auto rejected = fresh.onMessage(msg::kAnswerWithoutSecurity, std::vector<uint8_t>{0});
    CHECK(rejected.kind == Session::Event::Kind::PairingRejected);
    CHECK(!fresh.credentials().hasUserKey);
    CHECK(fresh.sendCommand(Command::Lock).empty());

    Session registered = sessionFor(testvectors::kUserKey, 1, true, 1, testvectors::kPairing.remoteNonce);
    CHECK(!registered.pairWithCard(cardKey, newKey).empty());
    CHECK(std::equal(registered.credentials().userKey.begin(), registered.credentials().userKey.end(),
                     newKey.begin()));
    const auto oldRejected = registered.onMessage(msg::kAnswerWithoutSecurity, std::vector<uint8_t>{0});
    CHECK(oldRejected.kind == Session::Event::Kind::PairingRejected);
    CHECK(registered.credentials().hasUserKey);
    CHECK(registered.credentials().userId == 1);
    CHECK(std::equal(registered.credentials().userKey.begin(), registered.credentials().userKey.end(),
                     testvectors::kUserKey));
    const auto wire = registered.sendCommand(Command::Lock);
    Session reference = sessionFor(testvectors::kUserKey, 1, true, 1, testvectors::kPairing.remoteNonce);
    CHECK(!wire.empty());
    CHECK(wire == reference.sendCommand(Command::Lock));

    // A security failure while a pairing candidate is active also restores the
    // old credential rather than leaving the unconfirmed key installed.
    Session failedCandidate = sessionFor(testvectors::kUserKey, 1, true, 1, testvectors::kPairing.remoteNonce);
    CHECK(!failedCandidate.pairWithCard(cardKey, newKey).empty());
    const auto &frag = testvectors::kFragments[3];
    std::vector<uint8_t> oldKeyBody(frag.body, frag.body + frag.bodyLen);
    const auto authFailed = failedCandidate.onMessage(frag.messageId, oldKeyBody);
    CHECK(authFailed.kind == Session::Event::Kind::SecurityFailure);
    CHECK(failedCandidate.credentials().hasUserKey);
    CHECK(std::equal(failedCandidate.credentials().userKey.begin(),
                     failedCandidate.credentials().userKey.end(), testvectors::kUserKey));
    CHECK(failedCandidate.sendCommand(Command::Lock) ==
          sessionFor(testvectors::kUserKey, 1, true, 1, testvectors::kPairing.remoteNonce)
              .sendCommand(Command::Lock));
  }
}

// The gate that closes the setup access point, run outside the firmware. It has twice
// gone the wrong way at the bench: once refusing a phone that had already roamed to the
// home network (so the person got an error for doing the right thing), and before that
// ending the network while the page holding the result still needed it. Both shapes are
// pinned here so the next change answers to a check and not to a door test.
// Which slot a pairing candidate takes, and what is protected while it waits. The
// defect this pins: re-registration used to stage the candidate over the confirmed
// record for the same address (so that a repeated Key Card would not cost a second
// user id), and a scan or connect failure then discarded that slot - leaving the
// board with neither the old key nor a new one, and the lock it had been working
// with unreachable until a fresh registration burned a second user id.
void testPairingSlotPolicy() {
  using namespace eqiva::store;
  const std::array<uint8_t, 6> lockA{0x00, 0x1a, 0x22, 0x18, 0x44, 0xe2};
  const std::array<uint8_t, 6> lockB{0x00, 0x1a, 0x22, 0x18, 0x44, 0xe3};

  // A credential the lock already accepted is never the staging slot: the candidate
  // goes beside it, so a failed attempt still has something to discard.
  std::vector<SlotFacts> records{SlotFacts{true, true, lockA, false}};
  size_t slot = 0;
  CHECK(pickStageSlot(records, 4, lockA, slot) == StageSlot::UseFree);
  CHECK(slot == 1);

  // The old behaviour, expressed as the invariant it broke: no decision may hand
  // back the index of a confirmed record.
  for (size_t extra = 0; extra < 2; ++extra) {   // the store fills to 4 records, which is kMaxLocks
    size_t chosen = 0;
    const StageSlot decision = pickStageSlot(records, 4, lockA, chosen);
    CHECK(decision == StageSlot::NoFreeSlot || chosen >= records.size() || !records[chosen].valid ||
          !records[chosen].hasAddress || records[chosen].pending);
    records.push_back(SlotFacts{true, true, lockB, false});
  }

  // A pairing that is still pending for this address is re-staged in its own slot:
  // a repeated Key Card for an unconfirmed pairing costs no second user id.
  records.push_back(SlotFacts{true, true, lockA, true});
  CHECK(pickStageSlot(records, 4, lockA, slot) == StageSlot::ReusePending);
  CHECK(slot == 3);

  // A full store with nothing pending for that address refuses, rather than
  // destroying a working credential to make room.
  std::vector<SlotFacts> full{SlotFacts{true, true, lockA, false}, SlotFacts{true, true, lockB, false},
                              SlotFacts{true, true, lockB, false}, SlotFacts{true, true, lockB, false}};
  CHECK(pickStageSlot(full, 4, lockA, slot) == StageSlot::NoFreeSlot);

  // Once the lock confirms the candidate, the credential it replaced goes away -
  // and only the confirmed one for the same lock. Pending duplicates stay for the
  // recovery path, other locks stay untouched, the committed slot is never listed.
  const std::vector<SlotFacts> both{SlotFacts{true, true, lockA, false}, SlotFacts{true, true, lockA, true},
                                    SlotFacts{true, true, lockB, false}};
  const auto superseded = supersededOnCommit(both, 1, lockA);
  CHECK(superseded.size() == 1);
  CHECK(!superseded.empty() && superseded[0] == 0);
  CHECK(supersededOnCommit(both, 0, lockA).empty());
  // Another lock confirming replaces only its own older credential, never this one.
  CHECK(supersededOnCommit(both, 2, lockB).empty());

  // A first registration replaces nothing.
  CHECK(supersededOnCommit(std::vector<SlotFacts>{SlotFacts{true, true, lockA, true}}, 0, lockA).empty());
}

void testSetupFinishGate() {
  using namespace setup_finish;
  constexpr std::string_view kAp = "192.168.4.1";
  constexpr std::string_view kLan = "10.9.30.144";

  // The normal visit: the phone is still associated with the setup access point, so the
  // page asking for it is served from the access point's address.
  CHECK(decide({kAp, true, true}, kAp, kLan).action == Action::Finish);
  // The same page reached over the home network, after the phone roamed (or after the
  // person switched networks by hand). Refusing this is what left a person staring at
  // "not ready to finish" on 2026-12-03.
  CHECK(decide({kLan, true, true}, kAp, kLan).action == Action::Finish);
  CHECK(decide({"10.9.30.144:80", true, true}, kAp, kLan).action == Action::Finish);
  CHECK(decide({"192.168.4.1:80", true, true}, kAp, kLan).action == Action::Finish);

  // Door-only: the board never got an address, so there is nothing to hand over to and
  // the access point has to stay up. This is the only refusal the flow should ever show.
  Decision noLease = decide({"192.168.4.1", true, false}, kAp, "0.0.0.0");
  CHECK(noLease.action == Action::Refuse);
  CHECK(std::string_view(noLease.message) == "The board is not on your network yet");
  // Same, when the station associated but DHCP never answered.
  CHECK(decide({"192.168.4.1", true, true}, kAp, "0.0.0.0").action == Action::Refuse);

  // Nobody put network settings into this board in this session - the access point was
  // raised by hand - so closing it would strand the person on neither network.
  Decision noSave = decide({"192.168.4.1", false, true}, kAp, kLan);
  CHECK(noSave.action == Action::Refuse);
  CHECK(std::string_view(noSave.reason).find("no Wi-Fi save") == 0);

  // A page that is not ours, however it arrived: another host on the network, or the
  // captive window's own host.
  CHECK(decide({"10.9.30.99", true, true}, kAp, kLan).action == Action::Refuse);
  CHECK(decide({"captive.apple.com", true, true}, kAp, kLan).action == Action::Refuse);
  CHECK(decide({"", true, true}, kAp, kLan).action == Action::Refuse);
  // Only an exact address counts: 10.9.30.1 must not be taken for 10.9.30.144.
  CHECK(!hostIs("10.9.30.14", "10.9.30.1"));
  CHECK(!hostIs("10.9.30.1445", "10.9.30.144"));
  // Once the access point is gone its address identifies nothing, and a request with no
  // Host header must not be read as coming from it.
  CHECK(!hostIs("0.0.0.0", "0.0.0.0"));
  CHECK(decide({"192.168.4.1", true, true}, "0.0.0.0", kLan).action == Action::Refuse);
}

}  // namespace
// Policy for what a bolt report means during one actuation. The expectations come
// from the lock's measured behaviour - docs/eqiva/BENCH.md, 2026-12-02: the bolt
// may not begin moving for 5-15 s after COMMAND, the first STATUS_INFO after the
// command can name the position the bolt was already in, and OPENED is not the
// lock's word for an unlocked bolt. They are not transcribed from the firmware's
// own reasoning.
void testBoltMotionPolicy() {
  using namespace motion;

  CHECK(isPosition(LockStatus::Locked));
  CHECK(isPosition(LockStatus::Unlocked));
  CHECK(isPosition(LockStatus::Opened));
  CHECK(!isPosition(LockStatus::Moving));
  CHECK(!isPosition(LockStatus::Unknown));

  CHECK(targetPosition(Command::Lock) == LockStatus::Locked);
  CHECK(targetPosition(Command::Unlock) == LockStatus::Unlocked);
  CHECK(targetPosition(Command::Open) == LockStatus::Unknown);

  // Deciding not to move the bolt needs the position's own word. This is the
  // regression that made an unlock do nothing at all: a read answering OPENED was
  // taken as proof the bolt was already unlocked, so no COMMAND was ever sent.
  CHECK(alreadyAtTarget(Command::Unlock, LockStatus::Unlocked));
  CHECK(!alreadyAtTarget(Command::Unlock, LockStatus::Opened));
  CHECK(!alreadyAtTarget(Command::Unlock, LockStatus::Locked));
  CHECK(!alreadyAtTarget(Command::Unlock, LockStatus::Moving));
  CHECK(!alreadyAtTarget(Command::Unlock, LockStatus::Unknown));
  CHECK(alreadyAtTarget(Command::Lock, LockStatus::Locked));
  CHECK(!alreadyAtTarget(Command::Lock, LockStatus::Opened));
  CHECK(!alreadyAtTarget(Command::Lock, LockStatus::Unlocked));

  // Accepting a finished motion settles for the best evidence available, so OPENED
  // counts for UNLOCK here. The asymmetry with alreadyAtTarget is deliberate.
  CHECK(reachedTarget(Command::Unlock, LockStatus::Unlocked));
  CHECK(reachedTarget(Command::Unlock, LockStatus::Opened));
  CHECK(!reachedTarget(Command::Unlock, LockStatus::Locked));
  CHECK(reachedTarget(Command::Lock, LockStatus::Locked));
  CHECK(!reachedTarget(Command::Lock, LockStatus::Opened));

  // The central regression. A COMMAND only starts the motor, and this lock answers
  // the first question about 15 ms later with where the bolt already was. Treating
  // that as the verdict ended every unlock with "the lock ended in locked", and a
  // lock survived only when the first answer happened to be MOVING - which is what
  // "unlock never works, lock only sometimes" was.
  CHECK(observe(Command::Unlock, LockStatus::Locked, LockStatus::Locked, false, true) == Verdict::KeepWaiting);
  CHECK(observe(Command::Lock, LockStatus::Unlocked, LockStatus::Unlocked, false, true) == Verdict::KeepWaiting);

  // Past the window in which the motor may still start, the same report is a
  // verdict: the command did nothing.
  CHECK(observe(Command::Unlock, LockStatus::Locked, LockStatus::Locked, false, false) == Verdict::NeverMoved);

  // The commanded position is accepted whenever it is reported, whether or not
  // motion was seen in between: the lock is silent while the motor runs, so the
  // absence of a MOVING report proves nothing.
  CHECK(observe(Command::Unlock, LockStatus::Unlocked, LockStatus::Locked, false, true) == Verdict::ReachedTarget);
  CHECK(observe(Command::Unlock, LockStatus::Unlocked, LockStatus::Locked, true, true) == Verdict::ReachedTarget);
  CHECK(observe(Command::Lock, LockStatus::Locked, LockStatus::Unlocked, true, false) == Verdict::ReachedTarget);

  // OPENED counts for an unlock only as a change. A lock that says OPENED before
  // the command and OPENED after it has said nothing about the bolt, and calling
  // that a successful unlock is how a request comes to look done while nothing moved.
  CHECK(observe(Command::Unlock, LockStatus::Opened, LockStatus::Locked, false, true) == Verdict::ReachedTarget);
  CHECK(observe(Command::Unlock, LockStatus::Opened, LockStatus::Opened, false, true) == Verdict::KeepWaiting);
  CHECK(observe(Command::Unlock, LockStatus::Opened, LockStatus::Opened, false, false) == Verdict::NeverMoved);
  CHECK(observe(Command::Lock, LockStatus::Opened, LockStatus::Unlocked, false, true) != Verdict::ReachedTarget);

  // Motion observed, bolt at rest somewhere else: the lock actuated into the wrong
  // position, which is a different fault from never actuating.
  CHECK(observe(Command::Unlock, LockStatus::Locked, LockStatus::Unlocked, true, false) == Verdict::MovedElsewhere);
  CHECK(observe(Command::Unlock, LockStatus::Locked, LockStatus::Unknown, true, true) == Verdict::MovedElsewhere);

  // MOVING is never a verdict, and neither is Unknown: the deadline decides those.
  CHECK(observe(Command::Unlock, LockStatus::Moving, LockStatus::Locked, true, false) == Verdict::KeepWaiting);
  CHECK(observe(Command::Lock, LockStatus::Unknown, LockStatus::Unlocked, false, false) == Verdict::KeepWaiting);
  CHECK(observe(Command::Lock, LockStatus::Unknown, LockStatus::Unknown, true, true) == Verdict::KeepWaiting);

  // A position that moved without the lock ever reporting MOVING is still evidence
  // the bolt travelled, so it is reported as ending in the wrong place.
  CHECK(observe(Command::Lock, LockStatus::Unlocked, LockStatus::Locked, false, false) == Verdict::MovedElsewhere);
  CHECK(observe(Command::Lock, LockStatus::Opened, LockStatus::Locked, true, false) == Verdict::MovedElsewhere);

  // Opened after an unlock is the best available evidence in either direction, and
  // it cannot arise in practice: a read that answers Unlocked skips the command
  // altogether (alreadyAtTarget), so a session never starts from there.
  CHECK(observe(Command::Unlock, LockStatus::Opened, LockStatus::Unlocked, false, false) == Verdict::ReachedTarget);

  CHECK(std::string_view(verdictName(Verdict::NeverMoved)) == "never-moved");
  CHECK(std::string_view(verdictName(Verdict::ReachedTarget)) == "reached");
}

// Exercise the firmware admission/ownership code with a bounded host queue.
// The send deliberately wakes the consumer before returning to the producer.
void testRequestAdmission() {
  EqivaRequests requests;
  uint32_t now = UINT32_MAX - 1000;
  auto clock = [&] { return now; };
  std::promise<uint32_t> queued;
  std::promise<void> received;
  auto worker = std::async(std::launch::async, [&] {
    const uint32_t id = queued.get_future().get();
    received.set_value();
    return requests.snapshot().live(id);
  });
  const auto first = requests.admit(0, clock, [&](uint32_t id) {
    queued.set_value(id);
    received.get_future().wait();
    return true;
  });
  CHECK(first.seq == 1);
  CHECK(worker.get());

  // A poll captured this generation while the reconcile was still queued.
  const uint32_t poll = requests.snapshot().seq;
  CHECK(!requests.snapshot().ownsResult(poll, false, true));
  requests.awaitRead(first.seq);
  CHECK(requests.snapshot().ownsResult(first.seq, false, true));

  // Release two producers together. Only the admission lock protects the
  // fake send, just as it protects sequence assignment around xQueueSend.
  std::promise<void> start;
  auto gate = start.get_future().share();
  std::vector<uint32_t> queue;
  auto submit = [&](int target) {
    gate.wait();
    return requests.admit(target, clock, [&](uint32_t seq) {
      if (queue.size() == 2) return false;
      queue.push_back(seq);
      return true;
    });
  };
  auto home = std::async(std::launch::async, submit, 0);
  auto http = std::async(std::launch::async, submit, 1);
  start.set_value();
  auto a = home.get();
  auto b = http.get();
  CHECK(a.seq != b.seq);
  CHECK((queue == std::vector<uint32_t>{2, 3}));
  CHECK(a.replaced == a.seq - 1 && b.replaced == b.seq - 1);
  CHECK(std::string_view(a.replacedVerdict) == "superseded");
  CHECK(std::string_view(b.replacedVerdict) == "superseded");
  CHECK(submit(0).seq == 0); // Full: neither the target nor its deadline changes.
  const auto newest = requests.snapshot();
  CHECK(newest.live(3) && newest.target == (a.seq == 3 ? 0 : 1));
  CHECK(!newest.ownsResult(poll, false, true));
  CHECK(!newest.ownsResult(first.seq, true, false));
  CHECK(!requests.finish(first.seq, "failed"));
  requests.awaitRead(first.seq);
  CHECK(!requests.snapshot().awaitingRead);
  CHECK(!newest.expired(now + EqivaRequests::expiryMs - 1));
  now += EqivaRequests::expiryMs; // cross the 32-bit uptime wrap
  CHECK(newest.expired(now));
  queue.clear();
  const auto next = submit(0);
  CHECK(next.replaced == 3 && std::string_view(next.replacedVerdict) == "expired");
  CHECK(requests.finish(next.seq, "verified"));
  CHECK(!requests.finish(next.seq, "failed"));
  CHECK(std::string_view(requests.snapshot().verdict) == "verified");
  const auto failed = submit(1);
  CHECK(requests.finish(failed.seq, "failed"));
  CHECK(requests.snapshot().target == -1 && requests.snapshot().lastFinished == failed.seq);
  EqivaRequests rebooted;
  CHECK(rebooted.snapshot().seq == 0 && rebooted.snapshot().target == -1);

  // A request that already wrote a COMMAND keeps that fact across follow-up reads.
  // The follow-up session only reads (result.commandSent is false for it), so
  // without this bit the policy would see an unwritten request, choose Reconcile,
  // and send a second COMMAND - the lock's redundant-command double beep.
  EqivaRequests followup;
  const auto written = followup.admit(0, clock, [](uint32_t) { return true; });
  followup.awaitRead(written.seq);
  followup.markCommandWritten(written.seq);
  const auto afterWrite = followup.snapshot();
  CHECK(afterWrite.commandWritten && afterWrite.ownsResult(written.seq, false, true));
  CHECK(eqivaPolicy::nextStep({.ownsRequest = true, .requestLive = true, .reachedLock = true,
                               .boltMoving = true, .commandSent = afterWrite.commandWritten,
                               .followUpsLeft = 6}) == eqivaPolicy::Next::Read);
  CHECK(followup.finish(written.seq, "verified"));
  CHECK(!followup.snapshot().commandWritten);
  const auto fresh = followup.admit(1, clock, [](uint32_t) { return true; });
  CHECK(!followup.snapshot().commandWritten);
  followup.markCommandWritten(fresh.seq);
  CHECK(followup.snapshot().commandWritten);
}

// What the worker does next about a bolt it has just looked at. The two rules under
// test are `docs/eqiva/PLAN.md` 2U, and both were violated by the code this replaces:
// a request whose first read answered MOVING was closed with a verdict although no
// COMMAND had ever been written, and the follow-up that was meant to catch up with the
// bolt was a bare read that could report the bolt's resting place but never put it
// right. The expectations are written from the plan, not from the function.
void testBoltFollowUpPolicy() {
  using namespace eqivaPolicy;

  // The case that was got wrong: the bolt was travelling when the person asked, so the
  // session sent nothing. The request is not over - it is re-decided, in its own
  // session, inside the same deadline.
  CHECK(nextStep({.ownsRequest = true, .requestLive = true, .reachedLock = true, .boltMoving = true,
                  .followUpsLeft = 6}) == Next::Reconcile);
  // Same answer when the lock reached but would not name a position at all: silence is
  // not a verdict, and nothing has been written yet.
  CHECK(nextStep({.ownsRequest = true, .requestLive = true, .reachedLock = true,
                  .followUpsLeft = 6}) == Next::Reconcile);

  // A COMMAND that may have been delivered is watched, never repeated: a second write
  // mid-motion risks a motion nobody asked for. Every unwritten-follow-up answer above
  // becomes a read here, and that is the whole difference between the two kinds.
  CHECK(nextStep({.ownsRequest = true, .requestLive = true, .reachedLock = true, .boltMoving = true,
                  .commandSent = true, .followUpsLeft = 6}) == Next::Read);
  CHECK(nextStep({.ownsRequest = true, .requestLive = true, .reachedLock = true, .commandSent = true,
                  .followUpsLeft = 6}) == Next::Read);

  // A resting read ends the request wherever it ended, whether or not a command went
  // out: watching is for a bolt that is still travelling, and re-asking one that has
  // come to rest is how a single request becomes a row of motions.
  CHECK(nextStep({.ownsRequest = true, .requestLive = true, .reachedLock = true, .terminalRead = true,
                  .boltMoving = true, .commandSent = true, .followUpsLeft = 6}) == Next::Nothing);
  CHECK(nextStep({.ownsRequest = true, .requestLive = true, .reachedLock = true, .terminalRead = true,
                  .followUpsLeft = 6}) == Next::Nothing);

  // A session that never reached the lock says nothing about the bolt. Measured at the
  // bench, two such attempts back to back cost 17.6 s each of scanning, so those are
  // closed, not chased - even though nothing was written.
  CHECK(nextStep({.ownsRequest = true, .requestLive = true, .reachedLock = false, .boltMoving = true,
                  .followUpsLeft = 6}) == Next::Nothing);
  // And a request whose deadline has passed stops being chased, in both kinds.
  CHECK(nextStep({.ownsRequest = true, .requestLive = true, .requestExpired = true, .reachedLock = true,
                  .boltMoving = true, .followUpsLeft = 6}) == Next::Nothing);
  CHECK(nextStep({.ownsRequest = true, .requestLive = true, .requestExpired = true, .reachedLock = true,
                  .boltMoving = true, .commandSent = true, .followUpsLeft = 6}) == Next::Nothing);

  // The follow-up budget is per motion, not per attempt: a re-decide must not buy a
  // fresh run of sessions, or only the 120 s deadline bounds the radio.
  CHECK(nextStep({.ownsRequest = true, .requestLive = true, .reachedLock = true, .boltMoving = true,
                  .followUpsLeft = 1}) == Next::Reconcile);
  CHECK(nextStep({.ownsRequest = true, .requestLive = true, .reachedLock = true, .boltMoving = true,
                  .commandSent = true, .followUpsLeft = 1}) == Next::Read);
  CHECK(nextStep({.ownsRequest = true, .requestLive = true, .reachedLock = true, .boltMoving = true,
                  .followUpsLeft = 0}) == Next::Nothing);
  CHECK(nextStep({.ownsRequest = true, .requestLive = true, .reachedLock = true, .boltMoving = true,
                  .commandSent = true, .followUpsLeft = 0}) == Next::Nothing);

  // A read that does not carry the request can never move the bolt and can never
  // retire what somebody else asked for. This is a poll landing while an actuation is
  // in flight: it may keep watch, and that is all.
  CHECK(nextStep({.requestLive = true, .reachedLock = true, .boltMoving = true, .followUpsLeft = 6}) == Next::Nothing);
  CHECK(nextStep({.requestLive = true, .reachedLock = true, .terminalRead = true, .followUpsLeft = 6}) == Next::Nothing);
  // With nobody asking, a poll that sees the bolt travelling is worth another look.
  CHECK(nextStep({.reachedLock = true, .boltMoving = true, .followUpsLeft = 6}) == Next::Read);
  CHECK(nextStep({.reachedLock = true, .terminalRead = true, .boltMoving = true, .followUpsLeft = 6}) == Next::Nothing);
  CHECK(nextStep({.reachedLock = true, .boltMoving = true, .followUpsLeft = 0}) == Next::Nothing);

  // The words a bench run reads out of the log for these two kinds.
  CHECK(std::string_view(nextName(Next::Reconcile)) == "re-decide");
  CHECK(std::string_view(nextName(Next::Read)) == "read");
  CHECK(std::string_view(nextName(Next::Nothing)) == "none");
}

void testEqivaCalibration() {
  using namespace eqivaPolicy;
  using eqiva::LockStatus;

  // The morning this exists for (BENCH 40): the lock named a resting position, the
  // cells came out, and the reads that followed refused to name one. Nothing on the
  // wire says the cells were touched, so losing a position we already had, with no
  // command from us in between, is the signature - one read is enough.
  const Calibration knew{.needed = false, .unknownReads = 0, .sawPosition = true};
  Calibration lost = nextCalibration(knew, {.statusValid = true, .status = LockStatus::Unknown});
  CHECK(lost.needed);
  CHECK(lost.reason == CalibrationReason::PositionLost);

  // The other shape: the board was offline during the swap, so there was no position
  // to lose. One Unknown on its own is also what a lock says mid-motion, so it takes
  // kUnknownReadsToFlag command-free reads before anything is claimed.
  Calibration fresh{};
  for (uint8_t i = 1; i < kUnknownReadsToFlag; ++i) {
    fresh = nextCalibration(fresh, {.statusValid = true, .status = LockStatus::Unknown});
    CHECK(!fresh.needed);
  }
  fresh = nextCalibration(fresh, {.statusValid = true, .status = LockStatus::Unknown});
  CHECK(fresh.needed);
  CHECK(fresh.reason == CalibrationReason::UnknownReads);
  CHECK(fresh.unknownReads == kUnknownReadsToFlag);

  // A resting read ends a calibration sequence and clears the flag. Opened counts too:
  // the lock seeing its bolt is the whole question here - whether an Opened answer
  // means an unlocked bolt is the older, separate one (check 32).
  fresh = nextCalibration(fresh, {.statusValid = true, .status = LockStatus::Opened});
  CHECK(!fresh.needed);
  CHECK(fresh.reason == CalibrationReason::None);
  CHECK(fresh.unknownReads == 0);
  CHECK(fresh.sawPosition);
  fresh = nextCalibration(fresh, {.statusValid = true, .status = LockStatus::Unknown});
  CHECK(fresh.reason == CalibrationReason::PositionLost);

  // Asking for a motion is not evidence about the cells. Unknown after a COMMAND must
  // not raise the flag: it is the normal answer from a lock that was just told to
  // move, and treating it as a calibration signal would fire on every actuation.
  Calibration asked{};
  for (uint8_t i = 0; i < 4 * kUnknownReadsToFlag; ++i) {
    asked = nextCalibration(asked, {.statusValid = true, .status = LockStatus::Unknown, .commandSent = true});
    CHECK(!asked.needed);
    CHECK(asked.unknownReads == 0);
  }
  // Interleaved still arrives: commands neither raise the flag nor erase the reads
  // taken while nobody had asked for anything.
  Calibration mixed{};
  mixed = nextCalibration(mixed, {.statusValid = true, .status = LockStatus::Unknown});
  mixed = nextCalibration(mixed, {.statusValid = true, .status = LockStatus::Unknown, .commandSent = true});
  mixed = nextCalibration(mixed, {.statusValid = true, .status = LockStatus::Unknown, .commandSent = true});
  mixed = nextCalibration(mixed, {.statusValid = true, .status = LockStatus::Unknown});
  CHECK(!mixed.needed);
  mixed = nextCalibration(mixed, {.statusValid = true, .status = LockStatus::Unknown});
  CHECK(mixed.needed);

  // Moving says nothing and changes nothing, in both directions: a poll landing
  // mid-motion neither raises the flag nor clears it.
  const Calibration mid = nextCalibration(knew, {.statusValid = true, .status = LockStatus::Moving});
  CHECK(!mid.needed && mid.sawPosition && mid.unknownReads == 0);
  const Calibration still = nextCalibration(lost, {.statusValid = true, .status = LockStatus::Moving});
  CHECK(still.needed && still.reason == CalibrationReason::PositionLost);

  // A session that never got a decodable status - out of range, wrong key, a link
  // that dropped - says nothing about the bolt either.
  CHECK(nextCalibration(lost, {.statusValid = false}).needed);
  CHECK(!nextCalibration(Calibration{}, {.statusValid = false}).needed);

  // The reason is a token a script matches on, so it is pinned here.
  CHECK(std::string(calibrationReasonName(CalibrationReason::PositionLost)) == "position-lost");
  CHECK(std::string(calibrationReasonName(CalibrationReason::UnknownReads)) == "unknown-reads");
  CHECK(std::string(calibrationReasonName(CalibrationReason::None)) == "none");
}

/**
 * @brief What to do when GAP refuses to start a radio procedure, and what to call it.
 *
 * The measured case this guards, bench board 2026-12-06 21:42:45:
 *
 *   [E][NimBLE] ble_gap_disc_ext_validate rc=15
 *   [E][EqivaBle] scan could not start
 *   [W][EqivaBle] 00:1a:22:18:44:56 not seen within 10000 ms over 0 scan passes
 *   [I][EqivaBle] status ... -> scan/peer-not-found total=1517ms scan=13ms
 *
 * rc 15 is BLE_HS_EBUSY: the connect cancelled one millisecond earlier was still
 * unwinding, so the radio never listened. The session blamed the lock. Two decisions
 * were wrong and both are decided in eqiva/gap.hpp: retry a refusal whose cause clears
 * by itself, and never report an unlistened scan as the peer being absent.
 */
void testGapRefusalPolicy() {
  // Retryable: state that clears on its own. The first of these is the measured one.
  CHECK(retryable(GapRefusal::Busy));
  CHECK(retryable(GapRefusal::Already));
  CHECK(retryable(GapRefusal::Preempted));
  CHECK(retryable(GapRefusal::TryAgain));

  // Not retryable: our own broken setup. Spending the scan budget on these would buy
  // nothing, and the caller needs to hear about the setup rather than about the lock.
  CHECK(!retryable(GapRefusal::InvalidParams));
  CHECK(!retryable(GapRefusal::Disabled));
  CHECK(!retryable(GapRefusal::Other));
  CHECK(!retryable(GapRefusal::None));

  // The sentence the owner is given. `peer-not-found` is a claim about the lock and is
  // only allowed when the radio actually listened for the budget.
  CHECK(scanError(ScanOutcome::Found) == ErrorCode::None);
  CHECK(scanError(ScanOutcome::NotSeen) == ErrorCode::PeerNotFound);
  CHECK(scanError(ScanOutcome::Refused) == ErrorCode::RadioUnavailable);
  CHECK(scanError(ScanOutcome::Refused) != ErrorCode::PeerNotFound);

  // Both tokens are read by other layers - the page maps them, a script greps for them -
  // so the mapping is pinned to the words, not just to the enum.
  CHECK(std::string(errorName(scanError(ScanOutcome::Refused))) == "radio-unavailable");
  CHECK(std::string(errorName(scanError(ScanOutcome::NotSeen))) == "peer-not-found");

  // Log tokens for the refusal itself, so a bench log can be searched by cause.
  CHECK(std::string(gapRefusalName(GapRefusal::Busy)) == "gap-busy");
  CHECK(std::string(gapRefusalName(GapRefusal::Already)) == "gap-already");
  CHECK(std::string(gapRefusalName(GapRefusal::Preempted)) == "preempted");
  CHECK(std::string(gapRefusalName(GapRefusal::Disabled)) == "host-disabled");
  CHECK(std::string(gapRefusalName(GapRefusal::Other)) == "refused");
}

/**
 * The two decisions behind recovering from a lost uplink on its own. Expectations
 * here come from the failure each rule exists to prevent, recorded in
 * docs/eqiva/BENCH.md, not from main/main.cpp's own reasoning:
 *
 *  - a disconnect counter that outlives a successful reconnect eventually raised the
 *    access point during a blip that had already recovered;
 *  - every clock that closed a live setup network cut a person off mid-form
 *    (2026-12-03, four of them), so only a portal the watchdog itself raised may be
 *    closed by a timer;
 *  - rebooting inside a save, an update, or a bolt's motion loses work nobody can
 *    finish, and rebooting with nothing stored cycles the board forever.
 */
void testWifiLossRecovery() {
  using namespace wifi_loss;
  constexpr uint32_t kGrace = 120000;
  constexpr uint32_t kTimeout = 120000;

  // ---- raising the portal ----
  // The station has an address: nothing to do.
  CHECK(decide({true, false, kGrace, false, false, 0, 500000}).action == Action::None);
  // Downtime is what counts, and it has to be continuous: just under the grace.
  CHECK(decide({true, false, kGrace, false, false, 500000 - (kGrace - 1), 500000}).action == Action::None);
  // Exactly at the grace the fallback fires.
  CHECK(decide({true, false, kGrace, false, false, 500000 - kGrace, 500000}).action == Action::RaisePortal);
  // A reconnect clears the clock, which is why a count of disconnect events is not
  // used anywhere: HomeSpan retries the station itself and every attempt drops it.
  CHECK(decide({true, false, kGrace, false, false, 0, 500000 + 10 * kGrace}).action == Action::None);

  // Off is off, both by the switch and by a grace period of zero.
  CHECK(decide({false, false, kGrace, false, false, 0, 500000}).action == Action::None);
  CHECK(decide({true, false, 0, false, false, 1, 500000}).action != Action::RaisePortal);

  // An Ethernet board has no uplink problem to solve with a Wi-Fi access point, and
  // its station is not carrying anything.
  CHECK(decide({true, true, kGrace, false, false, 1, 500000}).action == Action::None);

  // One portal per boot: a second entry would stop the web server that is serving
  // the first one and cut off whoever is sitting in it.
  CHECK(decide({true, false, kGrace, true, false, 1, 500000}).action == Action::None);
  CHECK(decide({true, false, kGrace, false, true, 1, 500000}).action == Action::None);

  // millis() rolls over at 49.7 days, which is inside the life of a board mounted at
  // a door. Unsigned subtraction keeps the downtime correct across it.
  CHECK(decide({true, false, kGrace, false, false, UINT32_MAX - 1000, 500}).action == Action::None);
  CHECK(decide({true, false, 1000, false, false, UINT32_MAX - 1000, 500}).action == Action::RaisePortal);

  CHECK(downtimeMs(0, 500000) == 0);
  CHECK(downtimeMs(400000, 500000) == 100000);

  // ---- closing the portal the watchdog raised ----
  // The fork's deviation from the porting guide, and the one that matters most here:
  // a portal someone asked for (onboarding, a credential-free boot, Misc -> Start
  // AP) is ended by the browser's POST /setup/finish and by no clock whatsoever.
  const PortalWatch askedFor{
      .timeoutMs = kTimeout, .raisedByWatchdog = false, .upSinceMs = 0, .nowMs = 10 * kTimeout,
      .requestIdleMs = 10 * kTimeout, .clientAssociated = false, .saveInProgress = false,
      .otaInProgress = false, .lockOutputActive = false, .boltInMotion = false, .storedCredentials = true};
  CHECK(decideExit(askedFor).exit == Exit::Hold);

  auto raised = askedFor;
  raised.raisedByWatchdog = true;
  CHECK(decideExit(raised).exit == Exit::Reboot);

  // A timeout of zero holds it open, which is how a bench run sits on a portal.
  raised.timeoutMs = 0;
  CHECK(decideExit(raised).exit == Exit::Hold);
  raised.timeoutMs = kTimeout;

  // The timer is idle-based, not a deadline, and it cannot fire before the portal has
  // been up long enough: requestIdleMs is large the moment a portal appears, because
  // the last request may be from the previous connection.
  raised.upSinceMs = 500000;
  raised.nowMs = 500001;
  raised.requestIdleMs = 900000;
  CHECK(decideExit(raised).exit == Exit::Hold);
  raised.nowMs = 500000 + kTimeout;
  CHECK(decideExit(raised).exit == Exit::Reboot);

  // Any web activity re-arms it.
  raised.requestIdleMs = kTimeout - 1;
  CHECK(decideExit(raised).exit == Exit::Hold);
  raised.requestIdleMs = kTimeout;

  // A client associated doubles the window: iOS auto-joins the network for its
  // captive probe and produces no traffic of its own, and someone typing a changed
  // passphrase is quieter than the timer.
  raised.requestIdleMs = kTimeout + 1;
  raised.clientAssociated = true;
  CHECK(decideExit(raised).exit == Exit::Hold);
  raised.requestIdleMs = kTimeout * 2;
  CHECK(decideExit(raised).exit == Exit::Reboot);
  raised.clientAssociated = false;

  // Nothing that is mid-work may be cut short.
  raised.saveInProgress = true;
  CHECK(decideExit(raised).exit == Exit::Hold);
  raised.saveInProgress = false;
  // The whole-partition update has no rollback; a reboot inside it leaves a board
  // with no application to boot.
  raised.otaInProgress = true;
  CHECK(decideExit(raised).exit == Exit::Hold);
  raised.otaInProgress = false;
  // The momentary output's automatic revert dies with the timer.
  raised.lockOutputActive = true;
  CHECK(decideExit(raised).exit == Exit::Hold);
  raised.lockOutputActive = false;
  // And the bolt, which nothing survives to follow up.
  raised.boltInMotion = true;
  CHECK(decideExit(raised).exit == Exit::Hold);
  raised.boltInMotion = false;

  // Without credentials a reboot buys nothing and the board cycles forever, so the
  // portal is held open. It is checked last on purpose: a guard that is really
  // holding the reboot off should be the reason reported, not this one.
  raised.storedCredentials = false;
  const ExitDecision noCreds = decideExit(raised);
  CHECK(noCreds.exit == Exit::Hold);
  CHECK(std::string_view(noCreds.reason) == "there are no stored credentials to retry");
  raised.storedCredentials = true;
  CHECK(decideExit(raised).exit == Exit::Reboot);
}

void testHomeKeyOutcomeUsable() {
  CHECK(homekey::outcomeUsable(true, true, true));
  CHECK(!homekey::outcomeUsable(true, false, true));
  CHECK(!homekey::outcomeUsable(true, true, false));
  CHECK(!homekey::outcomeUsable(true, false, false));
  CHECK(!homekey::outcomeUsable(false, true, true));
  CHECK(!homekey::outcomeUsable(false, false, false));
}

void testIssuerSync() {
  using Ids = std::vector<std::vector<uint8_t>>;
  const std::vector<uint8_t> a{0x0A, 0x01};
  const std::vector<uint8_t> b{0x0B, 0x02};
  const std::vector<uint8_t> c{0x0C, 0x03};

  CHECK(issuerSync::issuersToRemove({}, {}).empty());
  CHECK(issuerSync::issuersToRemove({a}, {a}).empty());
  CHECK(issuerSync::issuersToRemove({a, b}, {a}).empty());
  CHECK(issuerSync::issuersToRemove({a}, {a, b}) == Ids{b});
  CHECK(issuerSync::issuersToRemove({a}, {b, a, c}) == (Ids{b, c}));
  // Duplicate stored IDs are removed once; missing IDs are untouched.
  CHECK(issuerSync::issuersToRemove({a}, {b, b, a, b}) == Ids{b});
  // Empty IDs are handled deterministically.
  CHECK(issuerSync::issuersToRemove({a}, {{}, a, {}}) == Ids{{}});
  CHECK(issuerSync::issuersToRemove({}, {a, a}) == Ids{a});
  CHECK(issuerSync::issuersToRemove({{}, a}, {{}, a, b}) == Ids{b});
}

int main() {
  testRequestAdmission();
  testAesKnownAnswer();
  testCryptoVectors();
  testPadLengthClasses();
  testFramingVectors();
  testFramingRules();
  testDeframer();
  testSecureWireVectors();
  testPairingVector();
  testTranscripts();
  testStatusDecoding();
  testKeyCardParsing();
  testSessionGuards();
  testPairingSlotPolicy();
  testSetupFinishGate();
  testWifiLossRecovery();
  testBoltMotionPolicy();
  testBoltFollowUpPolicy();
  testEqivaCalibration();
  testGapRefusalPolicy();
  testHomeKeyOutcomeUsable();
  testIssuerSync();

  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
