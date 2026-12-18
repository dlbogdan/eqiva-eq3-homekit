// Host tests for the pure access-code msgpack decoder (L11): valid round-trip,
// type/size validation of every union field, malformed entries skipped safely,
// truncated/non-array/empty blobs rejected, and entry-count bounds.

#include "AccessCodeCodec.hpp"

#include <cstdio>
#include <string>
#include <vector>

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

struct Sink {
  msgpack_sbuffer sbuf;
  msgpack_packer packer;
  Sink() {
    msgpack_sbuffer_init(&sbuf);
    msgpack_packer_init(&packer, &sbuf, msgpack_sbuffer_write);
  }
  ~Sink() { msgpack_sbuffer_destroy(&sbuf); }
  Sink(const Sink&) = delete;
  Sink& operator=(const Sink&) = delete;
  std::vector<uint8_t> bytes() const {
    return std::vector<uint8_t>(reinterpret_cast<const uint8_t*>(sbuf.data),
                                reinterpret_cast<const uint8_t*>(sbuf.data) + sbuf.size);
  }
};

void packEntry(msgpack_packer& pk, uint16_t id, const std::string& code, uint8_t flags, uint8_t status) {
  msgpack_pack_array(&pk, 4);
  msgpack_pack_unsigned_short(&pk, id);
  msgpack_pack_str(&pk, code.size());
  msgpack_pack_str_body(&pk, code.data(), code.size());
  msgpack_pack_unsigned_char(&pk, flags);
  msgpack_pack_unsigned_char(&pk, status);
}

void testValidRoundTrip() {
  Sink sink;
  msgpack_pack_array(&sink.packer, 2);
  packEntry(sink.packer, 1, "1234", 0, 0);
  packEntry(sink.packer, 7, "987654", 2, 1);
  const std::vector<uint8_t> blob = sink.bytes();

  const auto decoded = accesscodes::decodeAccessCodes(blob.data(), blob.size());
  CHECK(decoded.ok);
  CHECK(!decoded.dropped_entries);
  CHECK(decoded.codes.size() == 2);
  if (decoded.codes.size() == 2) {
    CHECK(decoded.codes[0].id == 1);
    CHECK(decoded.codes[0].code == "1234");
    CHECK(decoded.codes[0].flags == 0);
    CHECK(decoded.codes[0].status == 0);
    CHECK(decoded.codes[1].id == 7);
    CHECK(decoded.codes[1].code == "987654");
    CHECK(decoded.codes[1].flags == 2);
    CHECK(decoded.codes[1].status == 1);
  }

  // Empty array is valid storage and yields no codes.
  Sink empty;
  msgpack_pack_array(&empty.packer, 0);
  const std::vector<uint8_t> empty_blob = empty.bytes();
  const auto empty_decoded = accesscodes::decodeAccessCodes(empty_blob.data(), empty_blob.size());
  CHECK(empty_decoded.ok);
  CHECK(!empty_decoded.dropped_entries);
  CHECK(empty_decoded.codes.empty());
}

void testMalformedEntriesSkipped() {
  Sink sink;
  msgpack_pack_array(&sink.packer, 12);

  // 0: valid
  packEntry(sink.packer, 1, "1234", 0, 0);

  // 1: entry is not an array
  msgpack_pack_unsigned_short(&sink.packer, 42);

  // 2: too-short array (3 fields)
  msgpack_pack_array(&sink.packer, 3);
  msgpack_pack_unsigned_short(&sink.packer, 2);
  msgpack_pack_str(&sink.packer, 4);
  msgpack_pack_str_body(&sink.packer, "2222", 4);
  msgpack_pack_unsigned_char(&sink.packer, 0);

  // 3: too-long array (5 fields)
  msgpack_pack_array(&sink.packer, 5);
  for (int i = 0; i < 5; ++i) msgpack_pack_unsigned_short(&sink.packer, static_cast<uint16_t>(i));

  // 4: non-string code field (u64 in the string union slot)
  msgpack_pack_array(&sink.packer, 4);
  msgpack_pack_unsigned_short(&sink.packer, 3);
  msgpack_pack_unsigned_short(&sink.packer, 1234);
  msgpack_pack_unsigned_char(&sink.packer, 0);
  msgpack_pack_unsigned_char(&sink.packer, 0);

  // 5: id is a string instead of an unsigned integer
  msgpack_pack_array(&sink.packer, 4);
  msgpack_pack_str(&sink.packer, 1);
  msgpack_pack_str_body(&sink.packer, "x", 1);
  msgpack_pack_str(&sink.packer, 4);
  msgpack_pack_str_body(&sink.packer, "3333", 4);
  msgpack_pack_unsigned_char(&sink.packer, 0);
  msgpack_pack_unsigned_char(&sink.packer, 0);

  // 6: id overflows uint16
  msgpack_pack_array(&sink.packer, 4);
  msgpack_pack_uint32(&sink.packer, 70000);
  msgpack_pack_str(&sink.packer, 4);
  msgpack_pack_str_body(&sink.packer, "4444", 4);
  msgpack_pack_unsigned_char(&sink.packer, 0);
  msgpack_pack_unsigned_char(&sink.packer, 0);

  // 7: flags overflows uint8
  msgpack_pack_array(&sink.packer, 4);
  msgpack_pack_unsigned_short(&sink.packer, 5);
  msgpack_pack_str(&sink.packer, 4);
  msgpack_pack_str_body(&sink.packer, "5555", 4);
  msgpack_pack_unsigned_short(&sink.packer, 300);
  msgpack_pack_unsigned_char(&sink.packer, 0);

  // 8: negative status
  msgpack_pack_array(&sink.packer, 4);
  msgpack_pack_unsigned_short(&sink.packer, 6);
  msgpack_pack_str(&sink.packer, 4);
  msgpack_pack_str_body(&sink.packer, "6666", 4);
  msgpack_pack_unsigned_char(&sink.packer, 0);
  msgpack_pack_int(&sink.packer, -1);

  // 9: status is a string
  msgpack_pack_array(&sink.packer, 4);
  msgpack_pack_unsigned_short(&sink.packer, 7);
  msgpack_pack_str(&sink.packer, 4);
  msgpack_pack_str_body(&sink.packer, "7777", 4);
  msgpack_pack_unsigned_char(&sink.packer, 0);
  msgpack_pack_str(&sink.packer, 1);
  msgpack_pack_str_body(&sink.packer, "0", 1);

  // 10: oversized code string (256 bytes > 255 cap)
  const std::string oversized(256, '9');
  msgpack_pack_array(&sink.packer, 4);
  msgpack_pack_unsigned_short(&sink.packer, 8);
  msgpack_pack_str(&sink.packer, oversized.size());
  msgpack_pack_str_body(&sink.packer, oversized.data(), oversized.size());
  msgpack_pack_unsigned_char(&sink.packer, 0);
  msgpack_pack_unsigned_char(&sink.packer, 0);

  // 11: valid again (with a 255-byte code at the accepted boundary)
  const std::string max_code(255, '1');
  packEntry(sink.packer, 9, max_code, 1, 2);

  const std::vector<uint8_t> blob = sink.bytes();
  const auto decoded = accesscodes::decodeAccessCodes(blob.data(), blob.size());
  CHECK(decoded.ok);
  CHECK(decoded.dropped_entries);
  CHECK(decoded.codes.size() == 2);
  if (decoded.codes.size() == 2) {
    CHECK(decoded.codes[0].id == 1 && decoded.codes[0].code == "1234");
    CHECK(decoded.codes[1].id == 9 && decoded.codes[1].code == max_code);
    CHECK(decoded.codes[1].flags == 1 && decoded.codes[1].status == 2);
  }
}

void testBadBlobsRejected() {
  const auto rejected = [](const std::vector<uint8_t>& blob, bool expect_ok) {
    const auto decoded = accesscodes::decodeAccessCodes(blob.data(), blob.size());
    CHECK(decoded.ok == expect_ok);
    CHECK(decoded.codes.empty());
  };

  // Null/empty.
  CHECK(!accesscodes::decodeAccessCodes(nullptr, 0).ok);
  const uint8_t zero = 0;
  CHECK(!accesscodes::decodeAccessCodes(&zero, 0).ok);
  rejected({}, false);

  // Top level is not an array (integer, map, string).
  Sink integer;
  msgpack_pack_unsigned_short(&integer.packer, 5);
  rejected(integer.bytes(), false);
  Sink map;
  msgpack_pack_map(&map.packer, 1);
  msgpack_pack_str(&map.packer, 1);
  msgpack_pack_str_body(&map.packer, "k", 1);
  msgpack_pack_unsigned_char(&map.packer, 1);
  rejected(map.bytes(), false);
  Sink str;
  msgpack_pack_str(&str.packer, 4);
  msgpack_pack_str_body(&str.packer, "1234", 4);
  rejected(str.bytes(), false);

  // Truncated blob: a valid header/entry cut before the end.
  Sink valid;
  msgpack_pack_array(&valid.packer, 1);
  packEntry(valid.packer, 1, "1234", 0, 0);
  std::vector<uint8_t> truncated = valid.bytes();
  truncated.pop_back();
  rejected(truncated, false);
  truncated = valid.bytes();
  truncated.resize(truncated.size() / 2);
  rejected(truncated, false);

  // Garbage bytes.
  rejected({0xC1, 0xC1, 0xC1}, false);
}

void testEntryCountBound() {
  Sink sink;
  msgpack_pack_array(&sink.packer, accesscodes::kMaxDecodedEntries + 20);
  for (uint32_t i = 0; i < accesscodes::kMaxDecodedEntries + 20; ++i) {
    packEntry(sink.packer, static_cast<uint16_t>(i + 1), "1234", 0, 0);
  }
  const std::vector<uint8_t> blob = sink.bytes();
  const auto decoded = accesscodes::decodeAccessCodes(blob.data(), blob.size());
  CHECK(decoded.ok);
  CHECK(decoded.dropped_entries);
  CHECK(decoded.codes.size() == accesscodes::kMaxDecodedEntries);
  if (!decoded.codes.empty()) {
    CHECK(decoded.codes.front().id == 1);
    CHECK(decoded.codes.back().id == accesscodes::kMaxDecodedEntries);
  }
}

}  // namespace

int main() {
  testValidRoundTrip();
  testMalformedEntriesSkipped();
  testBadBlobsRejected();
  testEntryCountBound();
  std::printf("access_code_codec_test: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
