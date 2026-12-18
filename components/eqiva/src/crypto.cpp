#include "eqiva/crypto.hpp"

#include <algorithm>
#include <atomic>
#include <cstring>

#include "mbedtls/aes.h"

#ifdef ESP_PLATFORM
#include "esp_random.h"
#else
#include <cstdio>
#include <cstdlib>
#endif

namespace eqiva {
namespace {

#ifdef EQIVA_CRYPTO_TEST_HOOK
std::atomic<int> g_cryptoFaultAfter{-1};
#endif


/**
 * @brief RAII ECB context so a multi-block operation sets the key once.
 *
 * Every EQIVA primitive needs several AES blocks with the same key; reusing one
 * context avoids repeated key expansion and keeps the hardware accelerator
 * acquisition to a single call per operation.
 */
class AesEcb {
public:
  explicit AesEcb(const AesKey &key) {
    mbedtls_aes_init(&m_ctx);
    m_ok = (mbedtls_aes_setkey_enc(&m_ctx, key.data(), 128) == 0);
  }

  ~AesEcb() {
    mbedtls_aes_free(&m_ctx);
  }

  AesEcb(const AesEcb &) = delete;
  AesEcb &operator=(const AesEcb &) = delete;

  bool ok() const {
    return m_ok;
  }

  bool block(const uint8_t *in, uint8_t *out) {
    if (!m_ok) {
      return false;
    }
#ifdef EQIVA_CRYPTO_TEST_HOOK
    const int remaining = g_cryptoFaultAfter.load(std::memory_order_relaxed);
    if (remaining == 0) {
      return false;
    }
    if (remaining > 0) {
      g_cryptoFaultAfter.store(remaining - 1, std::memory_order_relaxed);
    }
#endif
    return mbedtls_aes_crypt_ecb(&m_ctx, MBEDTLS_AES_ENCRYPT, in, out) == 0;
  }

private:
  mbedtls_aes_context m_ctx;
  bool m_ok = false;
};

constexpr size_t kBlockSize = 16;

size_t ceilTo(size_t value, size_t step) {
  if (step == 0) {
    return value;
  }
  return ((value + step - 1) / step) * step;
}

}  // namespace

bool aesEncryptBlock(const AesKey &key, const uint8_t *input, uint8_t *output) {
  AesEcb aes(key);
  return aes.block(input, output);
}

std::vector<uint8_t> computeNonce(uint8_t messageId, const SessionNonce &sessionNonce, uint16_t securityCounter) {
  std::vector<uint8_t> nonce;
  nonce.reserve(13);
  nonce.push_back(messageId);
  nonce.insert(nonce.end(), sessionNonce.begin(), sessionNonce.end());
  nonce.push_back(0);
  nonce.push_back(0);
  nonce.push_back(static_cast<uint8_t>((securityCounter >> 8) & 0xFFU));
  nonce.push_back(static_cast<uint8_t>(securityCounter & 0xFFU));
  return nonce;
}

std::optional<AuthValue> computeAuthenticationValue(std::span<const uint8_t> data, uint8_t messageId,
                                                    const SessionNonce &sessionNonce, uint16_t securityCounter,
                                                    const AesKey &key) {
  AesEcb aes(key);
  if (!aes.ok()) {
    return std::nullopt;
  }

  const std::vector<uint8_t> nonce = computeNonce(messageId, sessionNonce, securityCounter);

  // Length block: tag 9, the per-message nonce, then the plaintext length.
  uint8_t block[kBlockSize] = {};
  block[0] = 9;
  std::memcpy(block + 1, nonce.data(), nonce.size());
  block[14] = static_cast<uint8_t>((data.size() >> 8) & 0xFFU);
  block[15] = static_cast<uint8_t>(data.size() & 0xFFU);

  uint8_t acc[kBlockSize];
  if (!aes.block(block, acc)) {
    return std::nullopt;
  }

  // CBC-MAC-like chain over the zero-padded plaintext.
  const size_t paddedLen = ceilTo(data.size(), kBlockSize);
  uint8_t chained[kBlockSize];
  for (size_t offset = 0; offset < paddedLen; offset += kBlockSize) {
    uint8_t chunk[kBlockSize] = {};
    const size_t copyLen = std::min(kBlockSize, data.size() - offset);
    std::memcpy(chunk, data.data() + offset, copyLen);
    for (size_t i = 0; i < kBlockSize; ++i) {
      block[i] = static_cast<uint8_t>(acc[i] ^ chunk[i]);
    }
    if (!aes.block(block, chained)) {
      return std::nullopt;
    }
    std::memcpy(acc, chained, kBlockSize);
  }

  // Final block: tag 1, the same nonce, two zero bytes. Only the first four
  // bytes of its ciphertext are used.
  std::memset(block, 0, sizeof(block));
  block[0] = 1;
  std::memcpy(block + 1, nonce.data(), nonce.size());
  uint8_t tail[kBlockSize];
  if (!aes.block(block, tail)) {
    return std::nullopt;
  }
  AuthValue auth{};
  for (size_t i = 0; i < auth.size(); ++i) {
    auth[i] = static_cast<uint8_t>(acc[i] ^ tail[i]);
  }
  return auth;
}

std::optional<std::vector<uint8_t>> cryptData(std::span<const uint8_t> data, uint8_t messageId,
                                               const SessionNonce &sessionNonce, uint16_t securityCounter,
                                               const AesKey &key) {
  std::vector<uint8_t> out(data.size());
  if (data.empty()) {
    return out;
  }

  AesEcb aes(key);
  if (!aes.ok()) {
    return std::nullopt;
  }

  const std::vector<uint8_t> nonce = computeNonce(messageId, sessionNonce, securityCounter);
  uint8_t block[kBlockSize] = {};
  block[0] = 1;
  std::memcpy(block + 1, nonce.data(), nonce.size());

  const size_t blocks = (data.size() + kBlockSize - 1) / kBlockSize;
  for (size_t index = 0; index < blocks; ++index) {
    const uint16_t counter = static_cast<uint16_t>(index + 1);
    block[14] = static_cast<uint8_t>((counter >> 8) & 0xFFU);
    block[15] = static_cast<uint8_t>(counter & 0xFFU);

    uint8_t keystream[kBlockSize];
    if (!aes.block(block, keystream)) {
      return std::nullopt;
    }

    const size_t offset = index * kBlockSize;
    const size_t chunkLen = std::min(kBlockSize, data.size() - offset);
    for (size_t i = 0; i < chunkLen; ++i) {
      out[offset + i] = static_cast<uint8_t>(data[offset + i] ^ keystream[i]);
    }
  }
  return out;
}

std::vector<uint8_t> padSecureBody(std::span<const uint8_t> data) {
  // Secure bodies live on the 8 + 15*k length classes; see the reference
  // implementations' generic_ceil(len, 15, 8).
  size_t target = 8;
  while (target < data.size()) {
    target += 15;
  }
  std::vector<uint8_t> padded(target, 0);
  std::copy(data.begin(), data.end(), padded.begin());
  return padded;
}

bool isSecureBodyLength(size_t len) {
  if (len < 8) {
    return false;
  }
  return ((len - 8) % 15U) == 0U;
}

#ifdef EQIVA_CRYPTO_TEST_HOOK
void setCryptoFaultInjectionForTest(int blocksBeforeFailure) {
  g_cryptoFaultAfter.store(blocksBeforeFailure, std::memory_order_relaxed);
}
#endif

bool fillRandom(uint8_t *out, size_t len) {
  if (out == nullptr || len == 0) {
    return false;
  }
#ifdef ESP_PLATFORM
  esp_fill_random(out, len);
  return true;
#else
#if defined(__APPLE__) || defined(__FreeBSD__) || defined(__NetBSD__) || defined(__OpenBSD__) || defined(__BIONIC__)
  arc4random_buf(out, len);
  return true;
#else
  // Linux fallback without libbsd: the kernel RNG is the only portable source
  // that does not depend on a linking against a crypto library.
  std::FILE *urandom = std::fopen("/dev/urandom", "rb");
  if (urandom == nullptr) {
    return false;
  }
  const size_t read = std::fread(out, 1, len, urandom);
  std::fclose(urandom);
  return read == len;
#endif
#endif
}

}  // namespace eqiva
