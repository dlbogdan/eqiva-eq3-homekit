#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include "eqiva/types.hpp"

namespace eqiva {

using AesKey = std::array<uint8_t, 16>;
using SessionNonce = std::array<uint8_t, 8>;
using AuthValue = std::array<uint8_t, 4>;

/**
 * @brief AES-128 single-block ECB encryption.
 *
 * The EQIVA session layer never needs block chaining or decryption: both the
 * keystream generator and the authentication value are built from ECB
 * encrypt-only operations. Keeping this the only crypto primitive makes the
 * core layer portable between the ESP-IDF hardware AES accelerator and a host
 * build used by the unit tests.
 *
 * @param key 16-byte session or card key.
 * @param input Exactly 16 bytes.
 * @param output Exactly 16 bytes; may alias nothing in @p input.
 * @return false when the underlying AES implementation rejected the key.
 */
bool aesEncryptBlock(const AesKey &key, const uint8_t *input, uint8_t *output);

/**
 * @brief Build the 13-byte per-message nonce.
 *
 * Layout: messageId, session nonce (8), two zero bytes, security counter
 * (2, big endian).
 */
std::vector<uint8_t> computeNonce(uint8_t messageId, const SessionNonce &sessionNonce, uint16_t securityCounter);

/**
 * @brief Compute the 4-byte authentication value of a message body.
 *
 * @param data Plaintext body, i.e. before or after encryption, never the
 *             security counter or the authentication value itself.
 * @param messageId Message type identifier.
 * @param sessionNonce Local nonce for received messages, remote nonce for sent ones.
 * @param securityCounter Counter used for this message.
 * @param key User key, or card key while pairing.
 */
/**
 * @return The authentication value, or std::nullopt when the AES primitive
 *         failed. Callers must never treat zero output as a valid value.
 */
std::optional<AuthValue> computeAuthenticationValue(std::span<const uint8_t> data, uint8_t messageId,
                                                    const SessionNonce &sessionNonce, uint16_t securityCounter,
                                                    const AesKey &key);

/**
 * @brief XOR the AES keystream over a body; encrypt and decrypt are the same call.
 *
 * The body is NOT padded here. Callers must pad an outgoing secure body to the
 * protocol block size (see padSecureBody) before encrypting, otherwise the
 * lock rejects the authentication value.
 */
/**
 * @return Encrypted/decrypted bytes, or std::nullopt when the AES primitive
 *         failed. Never returns an all-zero buffer as if it were ciphertext.
 */
std::optional<std::vector<uint8_t>> cryptData(std::span<const uint8_t> data, uint8_t messageId,
                                               const SessionNonce &sessionNonce, uint16_t securityCounter,
                                               const AesKey &key);

/**
 * @brief Pad an outgoing secure body to the protocol length class.
 *
 * Secure bodies are padded to the smallest length of the form 8 + 15*k that is
 * at least @p len. A body already on a length class is returned unchanged.
 */
std::vector<uint8_t> padSecureBody(std::span<const uint8_t> data);

/** @return True when @p len is already a valid secure body length. */
bool isSecureBodyLength(size_t len);

/**
 * @brief Fill @p out with cryptographically strong random bytes.
 *
 * Resolves to ESP-IDF's hardware RNG on the target and to the platform default
 * on the host, so the core component keeps no ESP-IDF include while the caller
 * still gets real randomness for session nonces and new user keys.
 */
bool fillRandom(uint8_t *out, size_t len);

#ifdef EQIVA_CRYPTO_TEST_HOOK
/**
 * @brief Test-only fault injection for host builds.
 *
 * Sets how many AES block operations succeed before one fails; -1 disables
 * injection. Only compiled into the dedicated host failure test.
 */
void setCryptoFaultInjectionForTest(int blocksBeforeFailure);
#endif

}  // namespace eqiva
