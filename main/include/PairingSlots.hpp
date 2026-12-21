#pragma once

// Where a pairing candidate lives while the lock has not accepted it yet.
//
// The rule this file exists to state: a staged credential never occupies the slot
// of a credential the lock has already accepted. Overwriting that slot - which is
// what re-registration used to do, so that a repeated Key Card would not cost a
// second user id - meant a re-registration that failed before it reached the lock
// (scan or connect failure) discarded the slot it had just written and left the
// board holding neither the old key nor a new one. A lock that was working stops
// working because of a failed attempt to improve it.
//
// Keeping both is safe because the store already prefers a confirmed credential
// over a pending one when it picks which lock to talk to (EqivaStore::primary), and
// the outcome-unknown path already expects a pending record to sit beside a working
// one. The candidate is dropped when it fails and the working credential is dropped
// only once the replacement is confirmed - both decided here.
//
// Deliberately free of ESP types: it describes the decision, so it is checked on the
// host (test/host, testPairingSlotPolicy) without NVS, FreeRTOS or a radio.

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace eqiva::store {

// The only facts about a stored record this decision uses.
struct SlotFacts {
  bool valid = false;
  bool hasAddress = false;
  std::array<uint8_t, 6> address{};
  bool pending = false;
};

enum class StageSlot {
  ReusePending,  // this address is already waiting for a confirmation: write over that
  UseFree,       // next to whatever is already stored, which stays untouched
  NoFreeSlot     // every slot holds something; refuse rather than destroy a credential
};

// Chosen slot for a candidate aimed at `address`, out of `maxSlots` slots.
template <typename Records>
inline StageSlot pickStageSlot(const Records &records, size_t maxSlots,
                               const std::array<uint8_t, 6> &address, size_t &slotOut) {
  for (size_t index = 0; index < records.size() && index < maxSlots; ++index) {
    const SlotFacts &record = records[index];
    if (record.valid && record.hasAddress && record.address == address && record.pending) {
      slotOut = index;
      return StageSlot::ReusePending;
    }
  }
  for (size_t index = 0; index < maxSlots; ++index) {
    if (index >= records.size() || !records[index].valid) {
      slotOut = index;
      return StageSlot::UseFree;
    }
  }
  slotOut = maxSlots;
  return StageSlot::NoFreeSlot;
}

// Records the candidate replaces once the lock confirms it: the other *confirmed*
// credentials for the same address. Pending duplicates are not listed - the
// recovery path still needs them to prove their key to the lock.
template <typename Records>
inline std::vector<size_t> supersededOnCommit(const Records &records, size_t committedSlot,
                                              const std::array<uint8_t, 6> &address) {
  std::vector<size_t> superseded;
  for (size_t index = 0; index < records.size(); ++index) {
    const SlotFacts &record = records[index];
    if (index == committedSlot || !record.valid || !record.hasAddress || record.address != address) {
      continue;
    }
    if (!record.pending) {
      superseded.push_back(index);
    }
  }
  return superseded;
}

}  // namespace eqiva::store
