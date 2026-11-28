#ifndef SSID_MANAGER_H
#define SSID_MANAGER_H

#include <cstdint>
#include <string>
#include <vector>

enum class WifiAuthType : uint8_t {
    Personal = 0,
    EnterprisePeapMschapv2 = 1,
};

struct SsidItem {
    std::string ssid;
    std::string password;
    WifiAuthType auth_type = WifiAuthType::Personal;
    std::string identity;
    std::string anonymous_identity;

    bool IsEnterprise() const {
        return auth_type == WifiAuthType::EnterprisePeapMschapv2;
    }
};

class SsidManager {
public:
    static SsidManager& GetInstance() {
        static SsidManager instance;
        return instance;
    }

    void AddSsid(const std::string& ssid, const std::string& password);
    void AddSsid(const SsidItem& item);
    void RemoveSsid(int index);
    void SetDefaultSsid(int index);
    void Clear();
    const std::vector<SsidItem>& GetSsidList() const { return ssid_list_; }

private:
    SsidManager();
    ~SsidManager();

    void LoadFromNvs();
    void SaveToNvs();

    std::vector<SsidItem> ssid_list_;
};

#endif // SSID_MANAGER_H
