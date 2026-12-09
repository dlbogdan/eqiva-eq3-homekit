#pragma once

#include "msgpack.h"

// Keep msgpack's growing buffer and remember write failures across nested
// pack calls. A partial record must never replace a good blob in NVS.
class PackedBlob {
public:
    PackedBlob() { msgpack_packer_init(&packer, this, append); }
    ~PackedBlob() { msgpack_sbuffer_destroy(&buffer); }
    PackedBlob(const PackedBlob&) = delete;
    PackedBlob& operator=(const PackedBlob&) = delete;

    msgpack_packer packer{};
    const char* data() const { return buffer.data; }
    size_t size() const { return buffer.size; }
    bool ok() const { return !failed; }

private:
    msgpack_sbuffer buffer{};
    bool failed = false;

    static int append(void* ctx, const char* bytes, size_t count) {
        auto& self = *static_cast<PackedBlob*>(ctx);
        if (self.failed || msgpack_sbuffer_write(&self.buffer, bytes, count) != 0) {
            self.failed = true;
            return -1;
        }
        return 0;
    }
};
