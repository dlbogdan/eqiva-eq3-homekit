#pragma once

#include <cstdint>
#include <string>
#include <vector>
#include "AccessCodeTable.hpp"
#include "TLV8.h"

/**
 * @class AccessCodeManager
 * @brief Manages HomeKit Access Code entries behind the Access Code service.
 *
 * Implements the Access Code control-point TLV8 protocol (LIST/READ/ADD/
 * UPDATE/REMOVE operations), persists the code list to NVS, and validates
 * codes entered on the keypad. Validation, ID allocation and locking live in
 * the pure AccessCodeTable; this class owns TLV8 parsing/rendering and the NVS
 * codec.
 */
class AccessCodeManager {
public:
    static constexpr uint8_t MIN_CODE_LENGTH = 4;
    static constexpr uint8_t MAX_CODE_LENGTH = 16;
    static constexpr uint8_t MAX_ACCESS_CODES = 8;

    /**
     * @brief Construct a new Access Code Manager object.
     * @param min_length Minimum accepted access code length.
     * @param max_length Maximum accepted access code length.
     * @param max_codes The maximum number of codes that can be stored.
     */
    AccessCodeManager(uint8_t min_length = MIN_CODE_LENGTH,
                      uint8_t max_length = MAX_CODE_LENGTH,
                      uint8_t max_codes = MAX_ACCESS_CODES);

    /**
     * @brief Loads access codes from NVS. Must be called after construction.
     */
    void init();

    /**
     * @brief Processes a control-point write from the HomeKit controller.
     * @param request TLV8 containing the request payload.
     * @return A vector<uint8_t> containing the full TLV8 response.
     */
    std::vector<uint8_t> handle_write(TLV8& request);

    /**
     * @brief Validates if a given code string exists.
     * @param code The code to check.
     * @return true if the code is valid, false otherwise.
     */
    bool validateCode(const std::string& code) const;

    /**
     * @brief Deletes all stored access codes and erases them from NVS.
     *
     * Erases NVS first; on failure the in-memory table is left unchanged so
     * RAM and flash stay consistent. Returns whether the purge succeeded.
     */
    bool purge_codes();

    /**
     * @brief Erase the persisted access-code blob without a live manager.
     *
     * Used on unpair paths (last HomeKit controller removed, /reset_hk_pair)
     * where the keypad may be disabled and no AccessCodeManager exists.
     */
    static bool erasePersistedCodes();

    // Configured constraints (exposed for the supported-configuration characteristic)
    uint8_t minCodeLength() const { return table_.minLength(); }
    uint8_t maxCodeLength() const { return table_.maxLength(); }
    uint8_t maxCodes() const { return table_.maxCodes(); }

private:
    static constexpr const char* TAG = "AccessCodeManager";
    AccessCodeTable table_;

    // --- Operation handlers ---
    std::vector<uint8_t> list_codes(TLV8& response);
    std::vector<uint8_t> read_codes(TLV8& request, TLV8& response);
    std::vector<uint8_t> add_code(TLV8& request, TLV8& response);
    std::vector<uint8_t> remove_code(TLV8& request, TLV8& response);
    std::vector<uint8_t> update_code(TLV8& request, TLV8& response);

    // --- Helper functions ---
    /**
     * @brief Builds a single "Access Code Control Response" TLV fragment.
     * @param code The access code to serialize.
     * @return A TLV8 object representing the fragment.
     */
    TLV8 build_code_response_fragment(const AccessCode& code);

    /**
     * @brief Saves a snapshot of the access-code list to NVS.
     * @return true on success, false on failure.
     */
    bool save_codes(const std::vector<AccessCode>& codes);

    /**
     * @brief Extracts an identifier from a request fragment, accepting 1- or 2-byte encodings.
     * @param fragment TLV8 fragment containing the identifier tag.
     * @param id Output identifier.
     * @return true if the identifier tag was present.
     */
    static bool extract_id(TLV8& fragment, uint16_t& id);
};
