#pragma once
#include "ddk/store/Issuer.h"
#include "ddk/store/ReaderIdentity.h"
#include <cstdint>
#include <mutex>
#include <nvs.h>
#include <vector>

/**
 * @class NvsCredentialStore
 * @brief NVS-backed credential store with copy-on-read snapshots.
 *
 * Session/auth code never receives live references or spans into the stored
 * credential vectors. Readers copy a Snapshot under mutex_; writers either use
 * the small RAM-only mutators followed by save(), or open a SnapshotCredentialStore
 * for a multi-field transaction and commit it atomically with save().
 */
class NvsCredentialStore {
public:
    struct Snapshot {
        ddk::ReaderIdentity identity;
        std::vector<ddk::Issuer> issuers;
    };

    NvsCredentialStore();
    ~NvsCredentialStore();

    /** Opens the "SAVED_DATA" namespace and loads existing data. */
    bool begin();

    /** Consistent copy of everything, for UI/telemetry/session tasks. */
    Snapshot snapshot(uint64_t* generation_out = nullptr) const;
    ddk::ReaderIdentity identitySnapshot() const;
    std::vector<ddk::Issuer> issuersSnapshot() const;
    /** Increments on every in-RAM state change; lets sessions detect stale snapshots. */
    uint64_t generation() const;

    /** Provisions the reader identity if not already present. Does NOT save. */
    bool provision_identity(const ddk::ReaderIdentity& identity);

    /** Persists the current RAM state. Serialized with all other NVS writes. */
    bool save();

    /**
     * Applies the changes a session made to its snapshot (identity provisioning,
     * endpoint updates/additions/removals) to the live state, then persists
     * atomically. Fails without changing RAM or NVS when persistence fails.
     * `committed` receives the resulting live snapshot on success.
     */
    bool commitSessionChanges(const Snapshot& baseline,
                              const ddk::ReaderIdentity& modified_identity,
                              const std::vector<ddk::Issuer>& modified_issuers,
                              Snapshot& committed);

    /** Clears reader key material and persists atomically. */
    bool eraseReaderKey();

    /** Erases everything and publishes ACCESSDATA_CHANGED. */
    bool deleteAllReaderData();

    /** Adds an issuer if absent. Does NOT save — caller calls save(). */
    bool addIssuerIfNotExists(const std::vector<uint8_t>& issuerId,
                              const uint8_t* publicKey);

    /** Removes an issuer if present. Does NOT save — caller calls save(). */
    bool removeIssuerIfExists(const std::vector<uint8_t>& issuerId);

private:
    void loadLocked();
    bool persistLocked(const ddk::ReaderIdentity& identity,
                       const std::vector<ddk::Issuer>& issuers);

    ddk::ReaderIdentity identity_;
    std::vector<ddk::Issuer> issuers_;
    mutable std::mutex mutex_;
    nvs_handle handle_{};
    bool initialized_ = false;
    uint64_t generation_ = 0;

    static const char* TAG;
    static const char* NVS_KEY;
};
