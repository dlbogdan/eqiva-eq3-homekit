// Crypto failure propagation checks (L3). Compiled with EQIVA_CRYPTO_TEST_HOOK
// so AES block operations can be made to fail deterministically.
//
// The old behaviour returned an all-zero authentication value / ciphertext
// indistinguishable from a legitimate one. The session must instead report a
// security failure and leave counters/state safe for a retry.

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <vector>

#include "eqiva/crypto.hpp"
#include "eqiva/message.hpp"
#include "eqiva/session.hpp"

using namespace eqiva;

namespace {

int g_checks = 0;
int g_failures = 0;

#define CHECK(x) do { \
  ++g_checks; \
  if (!(x)) { \
    ++g_failures; \
    std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); \
  } \
} while (0)

SessionNonce testLocalNonce() {
  SessionNonce nonce{};
  for (size_t i = 0; i < nonce.size(); ++i) nonce[i] = static_cast<uint8_t>(0xa1 + i * 0x11);
  return nonce;
}

Session makeSession(const AesKey &key, uint8_t userId, bool hasKey, uint8_t assignedUserId,
                    const SessionNonce &remoteNonce) {
  Credentials credentials;
  credentials.userKey = key;
  credentials.userId = userId;
  credentials.hasUserKey = hasKey;
  Session session(credentials);
  const SessionNonce localNonce = testLocalNonce();
  session.open(localNonce);
  std::vector<uint8_t> info;
  info.push_back(assignedUserId);
  info.insert(info.end(), remoteNonce.begin(), remoteNonce.end());
  info.insert(info.end(), {0x00, 0x01, 0x07});
  const auto event = session.onMessage(msg::kConnectionInfo, info);
  CHECK(event.kind == Session::Event::Kind::ConnectionInfo);
  return session;
}

void testCryptoPrimitivesReportFailure() {
  AesKey key{};
  for (size_t i = 0; i < key.size(); ++i) key[i] = static_cast<uint8_t>(i);
  SessionNonce nonce{};
  const std::vector<uint8_t> data = {1, 2, 3, 4};

  // Failure on the first block: both primitives must return nullopt.
  setCryptoFaultInjectionForTest(0);
  CHECK(!computeAuthenticationValue(data, msg::kStatusRequest, nonce, 1, key).has_value());
  CHECK(!cryptData(data, msg::kStatusRequest, nonce, 1, key).has_value());
  uint8_t in[16] = {};
  uint8_t out[16] = {};
  CHECK(!aesEncryptBlock(key, in, out));

  // Failure after some successful blocks is still reported, not silent zeros.
  setCryptoFaultInjectionForTest(1);
  CHECK(!computeAuthenticationValue(data, msg::kStatusRequest, nonce, 1, key).has_value());
  setCryptoFaultInjectionForTest(1);
  CHECK(!cryptData(std::vector<uint8_t>(32, 0x5a), msg::kStatusRequest, nonce, 1, key).has_value());

  // Disabled hook: the same operations succeed.
  setCryptoFaultInjectionForTest(-1);
  CHECK(computeAuthenticationValue(data, msg::kStatusRequest, nonce, 1, key).has_value());
  CHECK(cryptData(data, msg::kStatusRequest, nonce, 1, key).has_value());
  CHECK(aesEncryptBlock(key, in, out));
}

void testSessionRefusesCryptoFailures() {
  AesKey key{};
  for (size_t i = 0; i < key.size(); ++i) key[i] = static_cast<uint8_t>(0x10 + i);
  SessionNonce remote{};
  for (size_t i = 0; i < remote.size(); ++i) remote[i] = static_cast<uint8_t>(0x80 + i);
  Session session = makeSession(key, 1, true, 1, remote);

  const uint16_t counterBefore = session.localCounter();
  setCryptoFaultInjectionForTest(0);
  CHECK(session.sendCommand(Command::Lock).empty());
  CHECK(session.requestStatus(DeviceTime{}).empty());
  CHECK(session.localCounter() == counterBefore);
  setCryptoFaultInjectionForTest(-1);

  // Build valid secure messages from the lock, make crypto fail while
  // receiving the first, then verify the session still safely accepts a later
  // message once crypto works again.
  const uint8_t plain[] = {0x30, 0x00, 0x03};
  const SessionNonce local = testLocalNonce();
  auto buildBody = [&](uint16_t counter) -> std::vector<uint8_t> {
    const auto encrypted =
        cryptData(std::span<const uint8_t>(plain, sizeof(plain)), msg::kStatusInfo, local, counter, key);
    CHECK(encrypted.has_value());
    const auto auth = computeAuthenticationValue(std::span<const uint8_t>(plain, sizeof(plain)), msg::kStatusInfo,
                                                 local, counter, key);
    CHECK(auth.has_value());
    if (!encrypted || !auth) return {};
    std::vector<uint8_t> body = *encrypted;
    body.push_back(static_cast<uint8_t>((counter >> 8) & 0xFF));
    body.push_back(static_cast<uint8_t>(counter & 0xFF));
    body.insert(body.end(), auth->begin(), auth->end());
    return body;
  };

  const std::vector<uint8_t> firstBody = buildBody(1);
  setCryptoFaultInjectionForTest(0);
  const auto failed = session.onMessage(msg::kStatusInfo, firstBody);
  CHECK(failed.kind == Session::Event::Kind::SecurityFailure);
  CHECK(failed.detail == "cryptographic operation failed");
  setCryptoFaultInjectionForTest(-1);

  const std::vector<uint8_t> laterBody = buildBody(2);
  const auto ok = session.onMessage(msg::kStatusInfo, laterBody);
  CHECK(ok.kind == Session::Event::Kind::StatusInfo);
  CHECK(session.remoteCounter() == 2);
}

}  // namespace

int main() {
  testCryptoPrimitivesReportFailure();
  testSessionRefusesCryptoFailures();
  std::printf("eqiva_crypto_failure_test: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
