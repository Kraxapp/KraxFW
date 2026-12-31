#pragma once

#include "core/Types.hpp"
#include "core/UsbProtocol.hpp"
#include <FS.h>
#include <cstddef>
#include <cstdint>
#include "core/OtaSession.hpp"

namespace krax {

struct ServiceHub;

/// USB-C CDC NDJSON protocol v2 handler (WiFi config, LittleFS addons, and USB-OTA).
class UsbProvisioner {
public:
    using ToastFn = void (*)(const char* msg, ToastTone tone);
    using OpenModuleFn = void (*)(const char* moduleId);

    static constexpr size_t kLineBufSize = usb::kLineBytes;

    void poll(ServiceHub& services, ToastFn onToast, OpenModuleFn onOpenModule = nullptr);
    bool isOtaActive() const { return ota_.active(); }
    bool transferring() const { return ota_.active() || addonUploadOpen_; }
    uint8_t progress() const { return ota_.progress(); }
    void cancelTransfer();

private:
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
    void handleAddonAbort(const char* line);
    void handleAddonDel(const char* line);
    void handleAddonRun(const char* line, OpenModuleFn onOpenModule);

    void handleOtaBegin(const char* line, ToastFn onToast);
    void handleOtaChunk(char* line, ToastFn onToast);
    void handleOtaCommit(const char* line, ToastFn onToast);
    void handleOtaAbort(ToastFn onToast);
    void reportOtaError(const char* error, ToastFn onToast) const;
    void handleRebootBootloader();

    void cleanupAddonTmp();

    usb::Receiver rx_{};
    uint32_t lastTransferMs_ = 0;

    bool addonUploadOpen_ = false;
    File addonFile_;
    char addonSlug_[41]{};
    size_t addonBytes_ = 0;
    size_t addonExpectedBytes_ = 0;
    uint32_t addonCrc_ = 0;

    OtaSession ota_;
};

} // namespace krax
