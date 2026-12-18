#pragma once
#include <algorithm>
#include <cstdint>
#include <vector>

namespace issuerSync {

using IssuerId = std::vector<uint8_t>;

/**
 * Returns the stored issuer IDs that no longer correspond to a paired
 * controller, deduplicated in first-seen order. Pure helper so controller
 * sync does not iterate a live store span while removing entries.
 */
inline std::vector<IssuerId> issuersToRemove(
    const std::vector<IssuerId>& currentIds,
    const std::vector<IssuerId>& storedIds) {
    std::vector<IssuerId> remove;
    for (const auto& stored : storedIds) {
        const bool stillPaired =
            std::find(currentIds.begin(), currentIds.end(), stored) != currentIds.end();
        if (stillPaired) {
            continue;
        }
        if (std::find(remove.begin(), remove.end(), stored) == remove.end()) {
            remove.push_back(stored);
        }
    }
    return remove;
}

}  // namespace issuerSync
