#pragma once

#include "core/Types.hpp"
#include "core/UsbProtocol.hpp"
#include <FS.h>
#include "services/ServiceHub.hpp"
#include <cstddef>
#include <cstdint>
#include <esp_ota_ops.h>
#include <mbedtls/sha256.h>

namespace krax {

/// Pure USB-C CDC NDJSON protocol v2 handler (WiFi config, LittleFS addons, and USB-OTA).
class UsbProvisioner {
public:
    using ToastFn = void (*)(const char* msg, ToastTone tone);
    using OpenModuleFn = void (*)(const char* moduleId);

    static constexpr size_t kLineBufSize = usb::kLineBytes;
    ~UsbProvisioner();

    void poll(ServiceHub& services, ToastFn onToast, OpenModuleFn onOpenModule = nullptr);
    bool isOtaActive() const { return otaActive_; }
    bool transferring() const { return otaActive_ || addonUploadOpen_; }
    uint8_t progress() const {
        return otaExpectedBytes_ ? static_cast<uint8_t>(otaBytes_ * 100u / otaExpectedBytes_) : 0;
    }
    void cancelTransfer();

private:
    static constexpr size_t kMinOtaBytes = 65536;
    static constexpr size_t kAddonListPageSize = 8;

    void handleLine(char* line, ServiceHub& services, ToastFn onToast, OpenModuleFn onOpenModule);
    void sendHello(const ServiceHub& services);
    void sendError(const char* msg) const;

    void handleWifiSet(const char* line, ServiceHub& services, ToastFn onToast);
    void handleWifiList(const ServiceHub& services) const;
    void handleWifiDel(const char* line, ServiceHub& services);
    void handleModeSet(const char* line, ServiceHub& services);

    void handleAddonList(const char* line);
    void handleAddonBegin(const char* line);
    void handleAddonChunk(char* line);
    void handleAddonCommit(const char* line, ToastFn onToast);
    void handleAddonDel(const char* line);
    void handleAddonRun(const char* line, OpenModuleFn onOpenModule);

    void handleOtaBegin(const char* line, ToastFn onToast);
    void handleOtaChunk(char* line);
    void handleOtaCommit(const char* line, ToastFn onToast);
    void handleOtaAbort();
    void handleRebootBootloader();

    bool ensureLittleFs();
    void cleanupAddonTmp();
    void resetOtaState();
    void abortOta();

    usb::Receiver rx_{};
    uint32_t lastTransferMs_ = 0;
    bool fsReady_ = false;

    bool addonUploadOpen_ = false;
    File addonFile_;
    char addonSlug_[41]{};
    size_t addonBytes_ = 0;
    size_t addonExpectedBytes_ = 0;
    uint32_t addonCrc_ = 0;

    bool otaActive_ = false;
    esp_ota_handle_t otaHandle_ = 0;
    const esp_partition_t* otaPart_ = nullptr;
    size_t otaBytes_ = 0;
    size_t otaExpectedBytes_ = 0;
    char otaExpectedSha_[65]{};
    mbedtls_sha256_context otaShaCtx_{};
};

} // namespace krax
