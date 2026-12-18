#include "AccessCodeManager.hpp"
#include "AccessCodeCodec.hpp"
#include "esp_log.h"
#include "nvs.h"
#include "PackedBlob.hpp"
#include <algorithm>

namespace {
constexpr const char* kNvsNamespace = "acc_codes";
constexpr const char* kNvsKey = "access_codes";
}

namespace AcTlv {
    // Root Tags
    constexpr uint8_t TAG_OPERATION = 0x01;
    constexpr uint8_t TAG_CONTROL_REQUEST = 0x02;
    constexpr uint8_t TAG_CONTROL_RESPONSE = 0x03;

    // Sub-Tags (Request/Response)
    constexpr uint8_t TAG_IDENTIFIER = 0x01;
    constexpr uint8_t TAG_ACCESS_CODE = 0x02;
    constexpr uint8_t TAG_FLAGS = 0x03;
    constexpr uint8_t TAG_STATUS_CODE = 0x04;

    // Operations
    constexpr uint8_t OP_LIST = 0x01;
    constexpr uint8_t OP_READ = 0x02;
    constexpr uint8_t OP_ADD = 0x03;
    constexpr uint8_t OP_UPDATE = 0x04;
    constexpr uint8_t OP_REMOVE = 0x05;

    // Status Codes
    constexpr uint8_t STATUS_SUCCESS = AccessCodeStatus::Success;
    constexpr uint8_t STATUS_UNKNOWN = AccessCodeStatus::Unknown;
    constexpr uint8_t STATUS_EXCEEDED_MAX = AccessCodeStatus::ExceededMax;
    constexpr uint8_t STATUS_DUPLICATE = AccessCodeStatus::Duplicate;
    constexpr uint8_t STATUS_TOO_SHORT = AccessCodeStatus::TooShort;
    constexpr uint8_t STATUS_TOO_LONG = AccessCodeStatus::TooLong;
    constexpr uint8_t STATUS_INVALID_CHAR = AccessCodeStatus::InvalidChar;
    constexpr uint8_t STATUS_INVALID_REQUEST = AccessCodeStatus::InvalidRequest;
    constexpr uint8_t STATUS_DOES_NOT_EXIST = AccessCodeStatus::DoesNotExist;
}

AccessCodeManager::AccessCodeManager(uint8_t min_length, uint8_t max_length, uint8_t max_codes)
    : table_(min_length, max_length, max_codes,
             [this](const std::vector<AccessCode>& snapshot) { return save_codes(snapshot); },
             []() { return erasePersistedCodes(); }) {}

void AccessCodeManager::init() {
    nvs_handle handle;
    if (nvs_open(kNvsNamespace, NVS_READONLY, &handle) != ESP_OK) {
        ESP_LOGI(TAG, "No access codes found in NVS. Starting fresh.");
        return;
    }
    size_t blob_len = 0;
    esp_err_t err = nvs_get_blob(handle, kNvsKey, NULL, &blob_len);
    if (err != ESP_OK || blob_len == 0) {
        nvs_close(handle);
        ESP_LOGI(TAG, "No access codes found in NVS. Starting fresh.");
        return;
    }
    std::vector<uint8_t> blob(blob_len);
    err = nvs_get_blob(handle, kNvsKey, blob.data(), &blob_len);
    nvs_close(handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to read access codes blob: %d", err);
        return;
    }

    accesscodes::DecodeResult decoded = accesscodes::decodeAccessCodes(blob.data(), blob.size());
    if (!decoded.ok) {
        ESP_LOGE(TAG, "Failed to deserialize access codes. Starting fresh.");
        return;
    }
    if (decoded.dropped_entries) {
        ESP_LOGW(TAG, "Ignored malformed access-code entries while loading from NVS");
    }
    ESP_LOGI(TAG, "Successfully loaded %zu access codes from NVS.", decoded.codes.size());
    table_.load(std::move(decoded.codes));
}

bool AccessCodeManager::save_codes(const std::vector<AccessCode>& codes) {
    PackedBlob blob;
    auto& pk = blob.packer;
    msgpack_pack_array(&pk, codes.size());
    for (const auto& code : codes) {
        msgpack_pack_array(&pk, 4);
        msgpack_pack_unsigned_short(&pk, code.id);
        msgpack_pack_str(&pk, code.code.size());
        msgpack_pack_str_body(&pk, code.code.data(), code.code.size());
        msgpack_pack_unsigned_char(&pk, code.flags);
        msgpack_pack_unsigned_char(&pk, code.status);
    }

    if (!blob.ok()) {
        ESP_LOGE(TAG, "Cannot pack access codes");
        return false;
    }
    nvs_handle handle;
    esp_err_t err = nvs_open(kNvsNamespace, NVS_READWRITE, &handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to open NVS namespace '%s': %d", kNvsNamespace, err);
        return false;
    }
    err = nvs_set_blob(handle, kNvsKey, blob.data(), blob.size());
    if (err == ESP_OK) {
        err = nvs_commit(handle);
    }
    nvs_close(handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to save access codes: %d", err);
        return false;
    }
    return true;
}

bool AccessCodeManager::erasePersistedCodes() {
    nvs_handle handle;
    esp_err_t err = nvs_open(kNvsNamespace, NVS_READWRITE, &handle);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Failed to open NVS namespace '%s' for purge: %d", kNvsNamespace, err);
        return false;
    }
    err = nvs_erase_key(handle, kNvsKey);
    if (err == ESP_OK) {
        err = nvs_commit(handle);
    }
    nvs_close(handle);
    if (err != ESP_OK && err != ESP_ERR_NVS_NOT_FOUND) {
        ESP_LOGE(TAG, "Failed to erase access codes from NVS: %d", err);
        return false;
    }
    return true;
}

bool AccessCodeManager::purge_codes() {
    if (!table_.purge()) {
        ESP_LOGE(TAG, "Failed to purge access codes; keeping the stored list");
        return false;
    }
    ESP_LOGI(TAG, "All access codes purged.");
    return true;
}

bool AccessCodeManager::validateCode(const std::string& code) const {
    if (table_.validateCode(code)) {
        ESP_LOGI(TAG, "Code is valid!");
        return true;
    }
    ESP_LOGW(TAG, "Code is invalid.");
    return false;
}

std::vector<uint8_t> AccessCodeManager::handle_write(TLV8& request_tlv) {
    TLV8_itc op_it = request_tlv.find(AcTlv::TAG_OPERATION);
    if (op_it == request_tlv.end()) {
        ESP_LOGE(TAG, "Access Code write is missing operation tag.");
        return {};
    }

    uint8_t operation = op_it->getVal<uint8_t>();
    ESP_LOGI(TAG, "Handling Access Code operation: %d", operation);

    TLV8 response_tlv;
    response_tlv.add(AcTlv::TAG_OPERATION, operation); // Response must include the operation

    switch (operation) {
        case AcTlv::OP_LIST:
            return list_codes(response_tlv);
        case AcTlv::OP_READ:
            return read_codes(request_tlv, response_tlv);
        case AcTlv::OP_ADD:
            return add_code(request_tlv, response_tlv);
        case AcTlv::OP_UPDATE:
            return update_code(request_tlv, response_tlv);
        case AcTlv::OP_REMOVE:
            return remove_code(request_tlv, response_tlv);
        default:
            ESP_LOGW(TAG, "Unhandled Access Code operation: %d", operation);
            return {};
    }
}

/**
 * @brief Pack a TLV8 value without reinterpreting scalar fields as nested TLV.
 *
 * HomeSpan's unpacker treats value bytes as a TLV stream, and its add() merges
 * adjacent same-tag items. Packing directly and inserting a zero-length type 0
 * separator between bulk responses keeps the operation scalar intact and stops
 * later code entries from being hidden inside the first one.
 */
static std::vector<uint8_t> pack_tlv(TLV8& tlv) {
    std::vector<uint8_t> out(tlv.pack_size());
    if (!out.empty()) {
        tlv.pack(out.data());
    }
    return out;
}

static void append_control_response(TLV8& response, TLV8& fragment) {
    if (response.find(AcTlv::TAG_CONTROL_RESPONSE) != response.end()) {
        response.add(0x00);
    }
    response.add(AcTlv::TAG_CONTROL_RESPONSE, fragment);
}

// --- Operation Handlers ---

std::vector<uint8_t> AccessCodeManager::list_codes(TLV8& response) {
    for (const auto& code_entry : table_.list()) {
        TLV8 fragment = build_code_response_fragment(code_entry);
        append_control_response(response, fragment);
    }
    return pack_tlv(response);
}

std::vector<uint8_t> AccessCodeManager::read_codes(TLV8& request, TLV8& response) {
    for (auto it = request.begin(); it != request.end(); ++it) {
        if (it->getTag() == AcTlv::TAG_CONTROL_REQUEST) {
            TLV8 req_fragment;
            req_fragment.unpack(it->get(), it->getLen());
            uint16_t id = 0;
            if (extract_id(req_fragment, id)) {
                AccessCode code{};
                if (table_.read(id, code)) {
                    TLV8 res_fragment = build_code_response_fragment(code);
                    append_control_response(response, res_fragment);
                } else {
                    AccessCode err_code{};
                    err_code.id = id;
                    err_code.status = AcTlv::STATUS_DOES_NOT_EXIST;
                    TLV8 res_fragment = build_code_response_fragment(err_code);
                    append_control_response(response, res_fragment);
                }
            }
        }
    }
    return pack_tlv(response);
}

std::vector<uint8_t> AccessCodeManager::add_code(TLV8& request, TLV8& response) {
    TLV8_itc req_it = request.find(AcTlv::TAG_CONTROL_REQUEST);
    if (req_it == request.end()) return {};

    TLV8 data_tlv;
    data_tlv.unpack(req_it->get(), req_it->getLen());

    TLV8_itc code_it = data_tlv.find(AcTlv::TAG_ACCESS_CODE);
    if (code_it == data_tlv.end()) return {};

    std::string new_code_str(reinterpret_cast<const char*>(code_it->get()), code_it->getLen());

    AccessCode result{};
    const uint8_t status = table_.add(new_code_str, result);
    if (status == AcTlv::STATUS_SUCCESS) {
        ESP_LOGI(TAG, "Added new access code with ID: %d", result.id);
    } else if (status == AcTlv::STATUS_UNKNOWN) {
        ESP_LOGE(TAG, "Failed to persist new access code; table unchanged");
    } else {
        ESP_LOGW(TAG, "Add rejected with status %d", status);
    }

    TLV8 fragment = build_code_response_fragment(result);
    response.add(AcTlv::TAG_CONTROL_RESPONSE, fragment);
    return pack_tlv(response);
}

std::vector<uint8_t> AccessCodeManager::remove_code(TLV8& request, TLV8& response) {
    TLV8_itc req_it = request.find(AcTlv::TAG_CONTROL_REQUEST);
    if (req_it == request.end()) return {};

    TLV8 req_fragment;
    req_fragment.unpack(req_it->get(), req_it->getLen());

    uint16_t id_to_remove = 0;
    if (!extract_id(req_fragment, id_to_remove)) return {};

    AccessCode response_code{};
    const uint8_t status = table_.remove(id_to_remove, response_code);
    if (status == AcTlv::STATUS_SUCCESS) {
        ESP_LOGI(TAG, "Removed access code with ID: %d", id_to_remove);
    } else if (status == AcTlv::STATUS_UNKNOWN) {
        ESP_LOGE(TAG, "Failed to persist removal of access code ID %d; table unchanged", id_to_remove);
    } else {
        ESP_LOGW(TAG, "Attempted to remove non-existent access code with ID: %d", id_to_remove);
    }

    TLV8 fragment = build_code_response_fragment(response_code);
    response.add(AcTlv::TAG_CONTROL_RESPONSE, fragment);
    return pack_tlv(response);
}

std::vector<uint8_t> AccessCodeManager::update_code(TLV8& request, TLV8& response) {
    TLV8_itc req_it = request.find(AcTlv::TAG_CONTROL_REQUEST);
    if (req_it == request.end()) return {};

    TLV8 req_fragment;
    req_fragment.unpack(req_it->get(), req_it->getLen());

    uint16_t id_to_update = 0;
    TLV8_itc code_it = req_fragment.find(AcTlv::TAG_ACCESS_CODE);
    if (!extract_id(req_fragment, id_to_update) || code_it == req_fragment.end()) {
        // Invalid request, missing identifier or new code
        return {};
    }

    std::string new_code_str(reinterpret_cast<const char*>(code_it->get()), code_it->getLen());
    AccessCode response_code{};
    const uint8_t status = table_.update(id_to_update, new_code_str, response_code);
    if (status == AcTlv::STATUS_SUCCESS) {
        ESP_LOGI(TAG, "Updated access code for ID: %d", id_to_update);
    } else if (status == AcTlv::STATUS_UNKNOWN) {
        ESP_LOGE(TAG, "Failed to persist update of access code ID %d; table unchanged", id_to_update);
    } else if (status == AcTlv::STATUS_DOES_NOT_EXIST) {
        ESP_LOGW(TAG, "Attempted to update non-existent access code with ID: %d", id_to_update);
    } else {
        ESP_LOGW(TAG, "Update rejected for ID %d with status %d", id_to_update, status);
    }

    TLV8 fragment = build_code_response_fragment(response_code);
    response.add(AcTlv::TAG_CONTROL_RESPONSE, fragment);
    return pack_tlv(response);
}

// --- Helper Function Implementations ---

TLV8 AccessCodeManager::build_code_response_fragment(const AccessCode& code) {
    TLV8 fragment_tlv;
    // Identifier is multi-byte little-endian so IDs above 255 survive round-trips
    fragment_tlv.add(AcTlv::TAG_IDENTIFIER, sizeof(code.id), reinterpret_cast<const uint8_t*>(&code.id));
    // Only add code string if status is success, otherwise it might not be available
    if (code.status == AcTlv::STATUS_SUCCESS && !code.code.empty()) {
        fragment_tlv.add(AcTlv::TAG_ACCESS_CODE, code.code.size(), reinterpret_cast<const uint8_t*>(code.code.data()));
    }
    fragment_tlv.add(AcTlv::TAG_FLAGS, code.flags);
    fragment_tlv.add(AcTlv::TAG_STATUS_CODE, code.status);
    return fragment_tlv;
}

bool AccessCodeManager::extract_id(TLV8& fragment, uint16_t& id) {
    TLV8_itc id_it = fragment.find(AcTlv::TAG_IDENTIFIER);
    if (id_it == fragment.end()) return false;
    id = id_it->getVal<uint16_t>();
    return true;
}
