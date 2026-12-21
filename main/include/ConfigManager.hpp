#pragma once
#include "config.hpp"
#include <cstddef>
#include <cstdint>
#include <nvs.h>
#include <variant>
#include <vector>
#include <string>
#include <map>
#include <mutex>
#include <functional>
#include <LittleFS.h>
#include "msgpack/object.h"

struct CertificateStatus {
  espConfig::CertType type;
  std::string issuer = "";
  std::string subject = "";
  std::string serial = "";
  std::string fingerprint = "";
  struct {
    std::string from = "";
    std::string to = "";
  } expiration = {};
  bool keyMatchesCert = false;
  std::string keyType = "";
};

class ConfigManager {
public:
    ConfigManager();
    ~ConfigManager();
    
    // Prevent copying (NVS handle cannot be safely copied)
    ConfigManager(const ConfigManager&) = delete;
    ConfigManager& operator=(const ConfigManager&) = delete;
    
    // Prevent moving (mutex cannot be moved)
    ConfigManager(ConfigManager&&) = delete;
    ConfigManager& operator=(ConfigManager&&) = delete;

    bool begin();

    // Copy-on-read access to a configuration section. All config readers that
    // run outside the boot path must use this (or getConfig(), which returns a
    // copy through the same mutex) so no task holds a reference into mutable
    // config strings/maps while another task saves an update.
    template <typename ConfigType>
    ConfigType snapshot() const;

    // Legacy name kept source-compatible; returns a copy under the mutex, not
    // a reference into the live config.
    template <typename ConfigType>
    ConfigType getConfig() const;

    template <typename ConfigType>
    bool deleteConfig();

    template <typename ConfigType>
    bool saveConfig();

    template <typename ConfigType>
    bool deserializeFromJson(const std::string& json_string);

    template <typename ConfigType>
    std::string serializeToJson();

    template <typename ConfigType>
    std::string updateFromJson(const std::string& json_string);

    // Apply JSON to a candidate copy, persist it to NVS and commit RAM under
    // the config lock; publish() runs only after a successful commit and the
    // lock has been released. On a parse/validation or persistence failure the
    // live config and persisted blob are left unchanged and publish() is not
    // called.
    template <typename ConfigType>
    bool updateAndSaveFromJson(const std::string& json_string,
                               std::string& result_json,
                               const std::function<void()>& publish);
    template <typename ConfigType>
    bool updateAndSaveFromJson(const std::string& json_string,
                               std::string& result_json);

    bool saveCertificate(espConfig::CertType certType, const std::string& certContent);
    bool deleteCertificate(espConfig::CertType certType);

    std::vector<CertificateStatus> getCertificatesStatus();
    espConfig::mqtt_ssl_t getMqttSslConfig() const;
    espConfig::https_certs_t getHttpsCertsConfig() const;

    bool setNVSLogLevel(const uint8_t level);
    bool getNVSLogLevel(uint8_t &level);
    bool setBacklogMaxSize(const uint16_t size);
    bool getBacklogMaxSize(uint16_t &size);

  private:
    enum class FieldType : uint8_t {
      Str, Bool, U8, U16, I8, Arr3, Arr4, Arr5, Arr7, ColorMap, StrMap, U8Arr6, U8Arr2
    };
    struct ConfigField {
      const char* section;
      const char* name;
      uint16_t offset;
      FieldType type;
    };
    static constexpr size_t kFieldCount = 102;
    static const ConfigField kConfigFields[kFieldCount];

    // Guards that table section names and sectionBase() agree; aborts at
    // boot otherwise. Called from begin().
    void verifyFieldTable();

    // A view over the config sections a helper operates on. Updating a config
    // builds a candidate copy and points a view at it, so the same field table
    // code can validate/serialize either the live state or a staged copy.
    struct ConfigView {
      espConfig::mqttConfig_t* mqtt = nullptr;
      espConfig::mqtt_ssl_t* ssl = nullptr;
      espConfig::https_certs_t* https = nullptr;
      espConfig::misc_config_t* misc = nullptr;
      espConfig::actions_config_t* actions = nullptr;
      void* sectionBase(const char* section) const;
    };
    // MISCDATA stores both the misc and actions sections in one NVS blob.
    struct MiscActionsState {
      espConfig::misc_config_t misc;
      espConfig::actions_config_t actions;
    };

    ConfigView liveView();

    // Field access: resolves a table entry to a typed pointer into the section
    // structs named by the view.
    template <typename T>
    static T* fieldPtr(ConfigView& view, const ConfigField& f) {
      return reinterpret_cast<T*>(reinterpret_cast<char*>(view.sectionBase(f.section)) + f.offset);
    }
    template <typename T>
    static const T* fieldPtr(const ConfigView& view, const ConfigField& f) {
      return reinterpret_cast<const T*>(reinterpret_cast<const char*>(view.sectionBase(f.section)) + f.offset);
    }
    const ConfigField* findField(const char* section, const char* name, size_t nameLen) const;
    // Bounded [begin, end) range of the table entries belonging to one section.
    struct FieldRange { const ConfigField* first; const ConfigField* last; };
    static FieldRange sectionRange(const char* section);

    void deserialize(msgpack_object obj, std::string key, ConfigView& view);

    template <typename ConfigType>
    std::vector<uint8_t> serialize(const ConfigView& view);
    template <typename ConfigType>
    std::string serializeToJsonView(const ConfigView& view);
    template <typename ConfigType>
    bool applyJson(const std::string& json_string, ConfigView& view);

    void loadConfigFromNvs(const char* key, ConfigView& view);
    bool saveConfigToNvs(const char* key, const ConfigView& view);
    static std::string pemToDer(const std::string& pem);
    static size_t mbedtlsParseLen(const std::string& content);
    void ensureMqttSslLoaded();
    void migrateMqttSslPemToDer();
    bool validateCertificateWithMbedTLS(const std::string& certContent, espConfig::CertType certType);
    bool validateCertificateContent(const std::string& certContent, espConfig::CertType certType);
    bool validatePrivateKeyContent(const std::string& keyContent);
    bool validateKeyCertPair(const std::string& privateKey, const std::string& certificate, const char* context);

    mutable std::mutex m_configMutex;
    espConfig::mqttConfig_t m_mqttConfig;
    espConfig::mqtt_ssl_t m_mqttSslConfig;
    espConfig::https_certs_t m_httpsCertsConfig;
    espConfig::misc_config_t m_miscConfig;
    espConfig::actions_config_t m_actionsConfig;
    nvs_handle m_nvsHandle = 0;
    bool m_isInitialized;
    static const char* TAG;
};

