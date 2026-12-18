#pragma once
#include "ReaderDataManager.hpp"
#include "ddk/store/CredentialStore.h"
#include <utility>
#include <vector>

/**
 * Session-owned snapshot view of NvsCredentialStore.
 *
 * DDK sessions/auth flows get stable, non-shared references and a span for
 * the lifetime of this object, so live mutations from another task can never
 * free memory out from under them. save() merges the session's changes back
 * into the backing store atomically and refreshes the local snapshot.
 */
class SnapshotCredentialStore : public ddk::CredentialStore {
public:
    explicit SnapshotCredentialStore(NvsCredentialStore& backing)
        : SnapshotCredentialStore(backing, backing.snapshot()) {}

    SnapshotCredentialStore(NvsCredentialStore& backing,
                            NvsCredentialStore::Snapshot snapshot)
        : backing_(backing), baseline_(std::move(snapshot)) {
        identity_ = baseline_.identity;
        issuers_ = baseline_.issuers;
    }

    const ddk::ReaderIdentity& reader_identity() const override {
        return identity_;
    }

    void provision_identity(const ddk::ReaderIdentity& identity) override {
        if (identity_.group_identifier.empty() &&
            identity_.sub_identifier.empty() &&
            identity_.private_key.empty()) {
            identity_ = identity;
        }
    }

    ddk::span<ddk::Issuer> issuers() override {
        return issuers_;
    }

    bool save() override {
        NvsCredentialStore::Snapshot committed;
        if (!backing_.commitSessionChanges(baseline_, identity_, issuers_, committed)) {
            return false;
        }
        baseline_ = std::move(committed);
        identity_ = baseline_.identity;
        issuers_ = baseline_.issuers;
        return true;
    }

private:
    NvsCredentialStore& backing_;
    NvsCredentialStore::Snapshot baseline_;
    ddk::ReaderIdentity identity_;
    std::vector<ddk::Issuer> issuers_;
};
