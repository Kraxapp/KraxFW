#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>

namespace krax {

// Serializes one update. No allocations or SDK resources are held when idle.
// A successful finish selects the next boot slot but does not reboot the MCU.
class OtaSession {
public:
    // Only the confirmed boot can complete the update.
    static constexpr uint8_t kVerifyProgress = 99;

    struct Receipt {
        const char* bootSlot = "";
        size_t bytes = 0;
        char sha256[65]{};
    };

    OtaSession();
    ~OtaSession();
    OtaSession(const OtaSession&) = delete;
    OtaSession& operator=(const OtaSession&) = delete;

    const char* begin(size_t size, const char* sha256, const char* version, const char* elf);
    const char* append(const uint8_t* bytes, size_t count);
    const char* finish(const char* sha256, Receipt& receipt);
    void cancel();
    bool active() const { return bool(state_); }
    size_t received() const;
    uint8_t progress() const;

private:
    struct State;
    std::unique_ptr<State> state_;
};

} // namespace krax
