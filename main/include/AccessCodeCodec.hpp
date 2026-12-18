#pragma once

// Pure msgpack decoder for the persisted access-code list (L11). Kept free of
// ESP-IDF/TLV8 types so the host suite can feed malformed blobs directly.
//
// Every union member access is guarded by the object's type and a field bound:
// a corrupt NVS blob must never make the old untyped `.via.u64` / `.via.str`
// reads reinterpret an unrelated union member. Malformed entries are skipped
// (reported via `dropped_entries`); a blob that cannot be unpacked, is not a
// top-level array, or is empty returns ok=false with no codes.

#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

#include "AccessCodeTable.hpp"
#include "msgpack.h"

namespace accesscodes {

/** Longest code string accepted from storage (HAP max code length is uint8_t). */
inline constexpr size_t kMaxStoredCodeBytes = 255;
/** Upper bound on the number of entries accepted from one blob. */
inline constexpr uint32_t kMaxDecodedEntries = 256;

struct DecodeResult {
  /** True when the blob unpacked and its top level was an array. */
  bool ok = false;
  /** True when at least one malformed or excess entry was skipped. */
  bool dropped_entries = false;
  std::vector<AccessCode> codes;
};

namespace detail {
inline bool unsignedField(const msgpack_object &field, uint64_t max) {
  return field.type == MSGPACK_OBJECT_POSITIVE_INTEGER && field.via.u64 <= max;
}

inline bool stringField(const msgpack_object &field) {
  if (field.type != MSGPACK_OBJECT_STR || field.via.str.size > kMaxStoredCodeBytes) {
    return false;
  }
  return field.via.str.size == 0 || field.via.str.ptr != nullptr;
}
}  // namespace detail

inline DecodeResult decodeAccessCodes(const uint8_t *blob, size_t blob_size) {
  DecodeResult result;
  if (blob == nullptr || blob_size == 0) {
    return result;
  }

  msgpack_zone zone;
  if (!msgpack_zone_init(&zone, MSGPACK_ZONE_CHUNK_SIZE)) {
    return result;
  }

  msgpack_object root;
  const msgpack_unpack_return unpacked = msgpack_unpack(
      reinterpret_cast<const char *>(blob), blob_size, nullptr, &zone, &root);
  if (unpacked != MSGPACK_UNPACK_SUCCESS || root.type != MSGPACK_OBJECT_ARRAY) {
    msgpack_zone_destroy(&zone);
    return result;
  }

  result.ok = true;
  const uint32_t count = root.via.array.size;
  if (count > kMaxDecodedEntries) {
    result.dropped_entries = true;
  }
  const uint32_t limit = count > kMaxDecodedEntries ? kMaxDecodedEntries : count;

  for (uint32_t i = 0; i < limit; ++i) {
    const msgpack_object &entry = root.via.array.ptr[i];
    if (entry.type != MSGPACK_OBJECT_ARRAY || entry.via.array.size != 4) {
      result.dropped_entries = true;
      continue;
    }
    const msgpack_object *fields = entry.via.array.ptr;
    if (!detail::unsignedField(fields[0], 0xFFFFU) || !detail::stringField(fields[1]) ||
        !detail::unsignedField(fields[2], 0xFFU) || !detail::unsignedField(fields[3], 0xFFU)) {
      result.dropped_entries = true;
      continue;
    }

    AccessCode code;
    code.id = static_cast<uint16_t>(fields[0].via.u64);
    code.code.assign(fields[1].via.str.ptr, fields[1].via.str.size);
    code.flags = static_cast<uint8_t>(fields[2].via.u64);
    code.status = static_cast<uint8_t>(fields[3].via.u64);
    result.codes.push_back(std::move(code));
  }

  msgpack_zone_destroy(&zone);
  return result;
}

}  // namespace accesscodes
