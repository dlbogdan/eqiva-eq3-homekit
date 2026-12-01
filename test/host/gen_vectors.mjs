#!/usr/bin/env node
/*
 * Generates C++ expectation vectors for the eqiva component.
 *
 * The protocol primitives here are transcribed from the ISC-licensed `keyble`
 * reference implementation (https://github.com/oyooyo/keyble, keyble.js and
 * message_types.js). They are kept here deliberately verbatim in behaviour:
 * the point of this file is that the firmware's independent implementation is
 * compared against the reference's arithmetic, not against our own reading of
 * it. Re-run whenever the protocol layer changes:
 *
 *   node test/host/gen_vectors.mjs <output.hpp>
 */

import { createCipheriv } from 'node:crypto';
import { writeFileSync } from 'node:fs';

const aesEcb = (key, data) => {
  const cipher = createCipheriv('aes-128-ecb', key, null);
  cipher.setAutoPadding(false);
  return Buffer.concat([cipher.update(data), cipher.final()]);
};

const padEnd = (buf, length, pad = 0) =>
  buf.length >= length ? buf : Buffer.concat([buf, Buffer.alloc(length - buf.length, pad)]);

const genericCeil = (x, step = 1, offset = 0) => Math.ceil((x - offset) / step) * step + offset;

const be16 = (value) => Buffer.from([(value >> 8) & 0xff, value & 0xff]);

const xorInto = (a, b, offset = 0) =>
  Buffer.from(a.map((byte, index) => byte ^ b[(index + offset) % b.length]));

const computeNonce = (messageId, sessionNonce, counter) =>
  Buffer.concat([Buffer.from([messageId]), sessionNonce, Buffer.from([0, 0]), be16(counter)]);

const computeAuth = (data, messageId, sessionNonce, counter, key) => {
  const nonce = computeNonce(messageId, sessionNonce, counter);
  const padded = padEnd(data, genericCeil(data.length, 16));
  let acc = aesEcb(key, Buffer.concat([Buffer.from([9]), nonce, be16(data.length)]));
  for (let offset = 0; offset < padded.length; offset += 16) {
    acc = aesEcb(key, xorInto(acc, padded, offset));
  }
  const tail = aesEcb(key, Buffer.concat([Buffer.from([1]), nonce, Buffer.from([0, 0])]));
  return Buffer.from(acc.slice(0, 4).map((byte, index) => byte ^ tail[index]));
};

const cryptData = (data, messageId, sessionNonce, counter, key) => {
  const nonce = computeNonce(messageId, sessionNonce, counter);
  const keystream = [];
  for (let index = 0; index < Math.ceil(data.length / 16); index += 1) {
    keystream.push(aesEcb(key, Buffer.concat([Buffer.from([1]), nonce, be16(index + 1)])));
  }
  return xorInto(data, Buffer.concat(keystream));
};

const padSecureBody = (data) => padEnd(data, genericCeil(data.length, 15, 8));

/** Body a client writes for a secure message. */
const clientWireBody = (plain, messageId, remoteNonce, counter, key) =>
  Buffer.concat([cryptData(padSecureBody(plain), messageId, remoteNonce, counter, key), be16(counter),
    computeAuth(padSecureBody(plain), messageId, remoteNonce, counter, key)]);

/** Body a lock writes; the client's local nonce is the lock's remote nonce. */
const lockWireBody = (plain, messageId, clientNonce, counter, key) =>
  clientWireBody(plain, messageId, clientNonce, counter, key);

const splitIntoChunks = (buf, size) => {
  const out = [];
  for (let i = 0; i < buf.length; i += size) out.push(buf.subarray(i, i + size));
  return out;
};

/** Reference fragmentation, including the zero padding of short fragments. */
const fragmentMessage = (messageId, body) => {
  const message = Buffer.concat([Buffer.from([messageId]), body]);
  const chunks = splitIntoChunks(message, 15);
  return chunks.map((chunk, index) =>
    Buffer.concat([Buffer.from([chunks.length - 1 - index + (index === 0 ? 128 : 0)]), padEnd(chunk, 15)]));
};

/** PAIRING_REQUEST body, following keyble's Key_Ble#pairing_request. */
const pairingWireBody = (userId, cardKey, newKey, counter, remoteNonce) =>
  Buffer.concat([
    Buffer.from([userId]),
    padEnd(cryptData(newKey, 0x04, remoteNonce, counter, cardKey), 22),
    be16(counter),
    computeAuth(padEnd(Buffer.concat([Buffer.from([userId]), newKey]), 23), 0x04, remoteNonce, counter, cardKey),
  ]);

// Deterministic inputs: a regression in this file must show up as a changed
// vector, never as a flaky test.
const seed = (bytes) => Buffer.from(bytes);
const USER_KEY = seed([0x01, 0x23, 0x45, 0x67, 0x89, 0xab, 0xcd, 0xef, 0xfe, 0xdc, 0xba, 0x98, 0x76, 0x54, 0x32, 0x10]);
const CARD_KEY = seed([0x01, 0x23, 0x45, 0x67, 0x89, 0xab, 0xcd, 0xef, 0x01, 0x23, 0x45, 0x67, 0x89, 0xab, 0xcd, 0xef]);
const LOCAL_NONCE = seed([0xa1, 0xb2, 0xc3, 0xd4, 0xe5, 0xf6, 0x07, 0x18]);
const REMOTE_NONCE = seed([0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88]);
const NEW_USER_KEY = seed([0xca, 0x78, 0xad, 0x9b, 0x96, 0x13, 0x14, 0x14, 0x35, 0x9e, 0x5e, 0x7c, 0xec, 0xfd, 0x7f, 0x9e]);

/* ------------------------------------------------------------------ vectors */

const cryptoCases = [];
for (const [messageId, counter, input] of [
  [0x82, 1, Buffer.from([0x19, 0x0b, 0x01, 0x12, 0x34, 0x56])],
  [0x87, 1, Buffer.from([0x01])],
  [0x87, 2, Buffer.from([0x00])],
  [0x90, 1, Buffer.concat([Buffer.from([0x01]), padEnd(Buffer.from('ESP_HOMEKIT', 'utf8'), 20)])],
  [0x82, 0xffff, Buffer.alloc(23, 0x5a)],
  [0x83, 7, Buffer.alloc(0)],
]) {
  const padded = padSecureBody(input);
  cryptoCases.push({
    messageId,
    counter,
    key: USER_KEY,
    nonce: LOCAL_NONCE,
    input,
    nonceOut: computeNonce(messageId, LOCAL_NONCE, counter),
    cryptOut: cryptData(padded, messageId, LOCAL_NONCE, counter, USER_KEY),
    paddedLen: padded.length,
    authOut: computeAuth(padded, messageId, LOCAL_NONCE, counter, USER_KEY),
  });
}

const secureCases = [];
for (const [label, messageId, plain] of [
  ['status-request', 0x82, Buffer.from([0x19, 0x0b, 0x01, 0x12, 0x34, 0x56])],
  ['command-unlock', 0x87, Buffer.from([0x01])],
  ['command-lock', 0x87, Buffer.from([0x00])],
  ['user-name-set', 0x90, Buffer.concat([Buffer.from([0x01]), padEnd(Buffer.from('ESP_HOMEKIT', 'utf8'), 20)])],
]) {
  secureCases.push({
    label,
    messageId,
    counter: 1,
    key: USER_KEY,
    nonce: REMOTE_NONCE,
    plain,
    wire: clientWireBody(plain, messageId, REMOTE_NONCE, 1, USER_KEY),
  });
}

const fragmentCases = [];
for (const [label, messageId, body] of [
  ['close', 0x06, Buffer.alloc(0)],
  ['fragment-ack', 0x00, Buffer.from([0x81])],
  ['connection-request', 0x02, Buffer.concat([Buffer.from([0x01]), LOCAL_NONCE])],
  ['status-info-from-lock', 0x83, lockWireBody(Buffer.from([0x30, 0x01, 0x03, 0x00, 0x00, 0x00]), 0x83, LOCAL_NONCE, 1, USER_KEY)],
  ['user-name-set-from-client', 0x90, clientWireBody(
    Buffer.concat([Buffer.from([0x01]), padEnd(Buffer.from('ESP_HOMEKIT', 'utf8'), 20)]), 0x90, REMOTE_NONCE, 1, USER_KEY)],
]) {
  fragmentCases.push({ label, messageId, body, fragments: fragmentMessage(messageId, body) });
}

const pairing = {
  userId: 1,
  counter: 1,
  cardKey: CARD_KEY,
  newKey: NEW_USER_KEY,
  remoteNonce: REMOTE_NONCE,
  wire: pairingWireBody(1, CARD_KEY, NEW_USER_KEY, 1, REMOTE_NONCE),
};
pairing.fragments = fragmentMessage(0x04, pairing.wire);

/* --------------------------------------------------------------- transcripts
 * Each transcript is one client-side session expressed as the notifications
 * the lock would emit. The C++ test replays them through Deframer + Session
 * and asserts the resulting events, which is what pins the session state
 * machine to the reference arithmetic.
 */

const CONNECTION_INFO = (userId, remoteNonce, boot, app) =>
  Buffer.concat([Buffer.from([userId]), remoteNonce, Buffer.from([0x00, boot, app])]);

const transcripts = [];

transcripts.push({
  label: 'pair-then-name',
  clientUserId: 255,
  clientHasUserKey: 0,
  clientPairs: 1,
  notifications: [
    ...fragmentMessage(0x03, CONNECTION_INFO(1, REMOTE_NONCE, 1, 7)),
    ...fragmentMessage(0x81, lockWireBody(Buffer.from([0x01]), 0x81, LOCAL_NONCE, 1, NEW_USER_KEY)),
    ...fragmentMessage(0x8f, lockWireBody(Buffer.alloc(0), 0x8f, LOCAL_NONCE, 2, NEW_USER_KEY)),
  ],
  expectEvents: [
    { kind: 1, status: 0, note: 'ConnectionInfo' },
    { kind: 5, status: 0, note: 'PairingAccepted' },
    { kind: 7, status: 0, note: 'UserNameAccepted' },
  ],
});

transcripts.push({
  label: 'status-locked-battery-low',
  clientUserId: 1,
  clientHasUserKey: 1,
  clientPairs: 0,
  notifications: [
    ...fragmentMessage(0x03, CONNECTION_INFO(1, REMOTE_NONCE, 1, 7)),
    ...fragmentMessage(0x83, lockWireBody(Buffer.from([0x30, 0x81, 0x03, 0x00, 0x00, 0x00]), 0x83, LOCAL_NONCE, 1, USER_KEY)),
  ],
  expectEvents: [
    { kind: 1, status: 0, note: 'ConnectionInfo' },
    { kind: 2, status: 3, note: 'StatusInfo LOCKED, battery low' },
  ],
});

transcripts.push({
  label: 'unlock-motion-then-terminal',
  clientUserId: 1,
  clientHasUserKey: 1,
  clientPairs: 0,
  notifications: [
    ...fragmentMessage(0x03, CONNECTION_INFO(1, REMOTE_NONCE, 1, 7)),
    ...fragmentMessage(0x05, Buffer.alloc(0)),
    ...fragmentMessage(0x83, lockWireBody(Buffer.from([0x30, 0x00, 0x01]), 0x83, LOCAL_NONCE, 1, USER_KEY)),
    ...fragmentMessage(0x83, lockWireBody(Buffer.from([0x30, 0x00, 0x02]), 0x83, LOCAL_NONCE, 2, USER_KEY)),
  ],
  expectEvents: [
    { kind: 1, status: 0, note: 'ConnectionInfo' },
    { kind: 3, status: 0, note: 'StatusChanged' },
    { kind: 2, status: 1, note: 'StatusInfo MOVING' },
    { kind: 2, status: 2, note: 'StatusInfo UNLOCKED' },
  ],
});

transcripts.push({
  label: 'replayed-status-is-rejected',
  clientUserId: 1,
  clientHasUserKey: 1,
  clientPairs: 0,
  notifications: [
    ...fragmentMessage(0x03, CONNECTION_INFO(1, REMOTE_NONCE, 1, 7)),
    ...fragmentMessage(0x83, lockWireBody(Buffer.from([0x30, 0x00, 0x03]), 0x83, LOCAL_NONCE, 5, USER_KEY)),
    ...fragmentMessage(0x83, lockWireBody(Buffer.from([0x30, 0x00, 0x02]), 0x83, LOCAL_NONCE, 5, USER_KEY)),
  ],
  expectEvents: [
    { kind: 1, status: 0, note: 'ConnectionInfo' },
    { kind: 2, status: 3, note: 'StatusInfo LOCKED' },
    { kind: 8, status: 0, note: 'SecurityFailure replay' },
  ],
});

transcripts.push({
  label: 'wrong-user-key-fails-auth',
  clientUserId: 1,
  clientHasUserKey: 1,
  clientPairs: 0,
  notifications: [
    ...fragmentMessage(0x03, CONNECTION_INFO(1, REMOTE_NONCE, 1, 7)),
    ...fragmentMessage(0x83, lockWireBody(Buffer.from([0x30, 0x00, 0x03]), 0x83, LOCAL_NONCE, 1, CARD_KEY)),
  ],
  expectEvents: [
    { kind: 1, status: 0, note: 'ConnectionInfo' },
    { kind: 8, status: 0, note: 'SecurityFailure authentication' },
  ],
});

/* ------------------------------------------------------------------ output */

class Pool {
  constructor() {
    this.decls = [];
  }
  add(buf, name) {
    this.decls.push(`static const uint8_t ${name}[${buf.length === 0 ? 1 : buf.length}] = {${(buf.length ? [...buf] : [0]).join(',')}};`);
    return name;
  }
  toString() {
    return this.decls.join('\n');
  }
}

const pool = new Pool();
let n = 0;
const name = (p) => `${p}_${n++}`;

const cryptoRows = cryptoCases.map((c) => {
  const key = pool.add(c.key, name('key'));
  const nonce = pool.add(c.nonce, name('nonce'));
  const input = pool.add(c.input, name('in'));
  const nonceOut = pool.add(c.nonceOut, name('nonceout'));
  const cryptOut = pool.add(c.cryptOut, name('cryptout'));
  const authOut = pool.add(c.authOut, name('authout'));
  return `  { ${c.messageId}, ${c.counter}, ${key}, ${c.key.length}, ${nonce}, ${c.nonce.length}, ${input}, ${c.input.length}, ${c.paddedLen}, ${nonceOut}, ${c.nonceOut.length}, ${cryptOut}, ${c.cryptOut.length}, ${authOut} },`;
}).join('\n');

const secureRows = secureCases.map((c) => {
  const key = pool.add(c.key, name('skey'));
  const nonce = pool.add(c.nonce, name('snonce'));
  const plain = pool.add(c.plain, name('splain'));
  const wire = pool.add(c.wire, name('swire'));
  return `  { "${c.label}", ${c.messageId}, ${c.counter}, ${key}, ${c.key.length}, ${nonce}, ${c.nonce.length}, ${plain}, ${c.plain.length}, ${wire}, ${c.wire.length} },`;
}).join('\n');

const fragmentRows = fragmentCases.map((c) => {
  const body = pool.add(c.body, name('fbody'));
  const flat = pool.add(Buffer.concat(c.fragments), name('fflat'));
  return `  { "${c.label}", ${c.messageId}, ${body}, ${c.body.length}, ${flat}, ${Buffer.concat(c.fragments).length}, ${c.fragments.length} },`;
}).join('\n');

const pairingKey = pool.add(pairing.cardKey, 'pair_cardkey');
const pairingNew = pool.add(pairing.newKey, 'pair_newkey');
const pairingNonce = pool.add(pairing.remoteNonce, 'pair_nonce');
const pairingWire = pool.add(pairing.wire, 'pair_wire');
const pairingFlat = pool.add(Buffer.concat(pairing.fragments), 'pair_flat');

const transcriptRows = transcripts.map((t) => {
  const flat = Buffer.concat(t.notifications);
  const notif = pool.add(flat, name('t_notif'));
  const lens = pool.add(Buffer.from(t.notifications.map((f) => f.length)), name('t_lens'));
  const kinds = pool.add(Buffer.from(t.expectEvents.map((e) => e.kind)), name('t_kinds'));
  const statuses = pool.add(Buffer.from(t.expectEvents.map((e) => e.status)), name('t_status'));
  return `  { "${t.label}", ${t.clientUserId}, ${t.clientHasUserKey}, ${t.clientPairs}, ${notif}, ${flat.length}, ${lens}, ${t.notifications.length}, ${kinds}, ${statuses}, ${t.expectEvents.length} },`;
}).join('\n');

const header = `// Generated by test/host/gen_vectors.mjs - do not edit by hand.
// Derived from the ISC-licensed keyble reference implementation.
#pragma once
#include <cstdint>
#include <cstddef>

namespace eqiva::testvectors {

${pool}

struct CryptoCase {
  uint8_t messageId;
  uint16_t counter;
  const uint8_t *key; size_t keyLen;
  const uint8_t *nonce; size_t nonceLen;
  const uint8_t *input; size_t inputLen;
  size_t paddedLen;
  const uint8_t *nonceOut; size_t nonceOutLen;
  const uint8_t *cryptOut; size_t cryptOutLen;
  const uint8_t *authOut;
};
inline constexpr CryptoCase kCrypto[] = {
${cryptoRows}
};

struct SecureCase {
  const char *label;
  uint8_t messageId;
  uint16_t counter;
  const uint8_t *key; size_t keyLen;
  const uint8_t *nonce; size_t nonceLen;
  const uint8_t *plain; size_t plainLen;
  const uint8_t *wire; size_t wireLen;
};
inline constexpr SecureCase kSecure[] = {
${secureRows}
};

struct FragmentCase {
  const char *label;
  uint8_t messageId;
  const uint8_t *body; size_t bodyLen;
  const uint8_t *flat; size_t flatLen;
  size_t fragmentCount;
};
inline constexpr FragmentCase kFragments[] = {
${fragmentRows}
};

struct PairingCase {
  uint8_t userId;
  uint16_t counter;
  const uint8_t *cardKey; size_t cardKeyLen;
  const uint8_t *newKey; size_t newKeyLen;
  const uint8_t *remoteNonce; size_t remoteNonceLen;
  const uint8_t *wire; size_t wireLen;
  const uint8_t *flat; size_t flatLen;
  size_t fragmentCount;
};
inline constexpr PairingCase kPairing = {
  ${pairing.userId}, ${pairing.counter}, ${pairingKey}, ${pairing.cardKey.length}, ${pairingNew}, ${pairing.newKey.length},
  ${pairingNonce}, ${pairing.remoteNonce.length}, ${pairingWire}, ${pairing.wire.length}, ${pairingFlat},
  ${Buffer.concat(pairing.fragments).length}, ${pairing.fragments.length}
};

// Session::Event::Kind values used by the transcripts:
// 1 ConnectionInfo, 2 StatusInfo, 3 StatusChanged, 5 PairingAccepted,
// 7 UserNameAccepted, 8 SecurityFailure.
struct TranscriptCase {
  const char *label;
  uint8_t clientUserId;
  uint8_t clientHasUserKey;
  /** Set when the client must issue PAIRING_REQUEST after session init. */
  uint8_t clientPairs;
  const uint8_t *notifications; size_t notificationsLen;
  const uint8_t *fragmentLengths; size_t fragmentCount;
  const uint8_t *expectKinds;
  const uint8_t *expectStatus;
  size_t expectCount;
};
inline constexpr TranscriptCase kTranscripts[] = {
${transcriptRows}
};

inline constexpr uint8_t kLocalNonce[8] = {${[...LOCAL_NONCE].join(',')}};
inline constexpr uint8_t kUserKey[16] = {${[...USER_KEY].join(',')}};
inline constexpr uint8_t kCardKey[16] = {${[...CARD_KEY].join(',')}};
inline constexpr uint8_t kNewUserKey[16] = {${[...NEW_USER_KEY].join(',')}};

}  // namespace eqiva::testvectors
`;

writeFileSync(process.argv[2] ?? 'vectors.hpp', header);
console.error(`wrote ${cryptoCases.length} crypto, ${secureCases.length} secure, ${fragmentCases.length} framing, ` +
  `${transcripts.length} transcript vectors`);
