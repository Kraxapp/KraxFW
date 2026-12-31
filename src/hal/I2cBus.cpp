#include "I2cBus.hpp"
#include "core/Logger.hpp"

namespace krax {
namespace {

class BusLock {
public:
    explicit BusLock(SemaphoreHandle_t mutex, uint32_t timeoutMs = 50)
        : held_(mutex && xSemaphoreTake(mutex, pdMS_TO_TICKS(timeoutMs)) == pdTRUE ? mutex : nullptr) {}
    ~BusLock() { if (held_) xSemaphoreGive(held_); }
    BusLock(const BusLock&) = delete;
    BusLock& operator=(const BusLock&) = delete;

    explicit operator bool() const { return held_ != nullptr; }

private:
    SemaphoreHandle_t held_;
};

bool probeLocked(TwoWire& wire, uint8_t addr) {
    wire.beginTransmission(addr);
    return wire.endTransmission(true) == 0;
}

} // namespace

I2cBus::~I2cBus() {
    end();
}

bool I2cBus::begin(TwoWire& wire, int8_t sda, int8_t scl, uint32_t freqHz) {
    // The owner sets up the mutex before sharing the bus with other tasks.
    if (!mutex_) mutex_ = xSemaphoreCreateMutexStatic(&mutexBuf_);
    const BusLock lock(mutex_);
    if (!lock) return false;
    if (isReady()) return wire_ == &wire && sda_ == sda && scl_ == scl && freqHz_ == freqHz;
    wire_ = &wire;
    sda_ = sda;
    scl_ = scl;
    freqHz_ = freqHz;
    return startLocked();
}

bool I2cBus::startLocked() {
    if (!wire_ || !wire_->begin(sda_, scl_, freqHz_)) return false;
    wire_->setTimeOut(25);
    ready_ = true;
    return true;
}

bool I2cBus::retryBegin() {
    const BusLock lock(mutex_);
    return lock && (isReady() || startLocked());
}

void I2cBus::end() {
    if (!mutex_) return;
    const BusLock lock(mutex_);
    if (!lock) {
        KRAX_LOGW("I2C", "end() timed out waiting for bus mutex");
        return;
    }
    if (isReady()) {
        ready_ = false;
        wire_->end();
    }
    wire_ = nullptr;
}

bool I2cBus::probe(uint8_t addr) {
    const BusLock lock(mutex_);
    return lock && isReady() && probeLocked(*wire_, addr);
}

Result<uint8_t> I2cBus::readReg8(uint8_t addr, uint8_t reg) {
    uint8_t value = 0;
    const auto err = read(addr, reg, &value, 1);
    return {value, err};
}

size_t I2cBus::readRegs(uint8_t addr, uint8_t reg, uint8_t* out, size_t len) {
    return read(addr, reg, out, len) == Error::None ? len : 0;
}

Error I2cBus::read(uint8_t addr, uint8_t reg, uint8_t* out, size_t len) {
    if (!out || !len || len > I2C_BUFFER_LENGTH) return Error::InvalidArg;
    const BusLock lock(mutex_);
    if (!lock) return mutex_ ? Error::Timeout : Error::NotReady;
    if (!isReady()) return Error::NotReady;

    wire_->beginTransmission(addr);
    if (wire_->write(reg) != 1) {
        wire_->endTransmission(true);
        return Error::BusError;
    }
    if (wire_->endTransmission(false) != 0 || wire_->requestFrom(addr, len, true) != len ||
        wire_->available() != static_cast<int>(len)) return Error::BusError;

    for (size_t i = 0; i < len; ++i) {
        const int value = wire_->read();
        if (value < 0) return Error::BusError;
        out[i] = static_cast<uint8_t>(value);
    }
    return Error::None;
}

Error I2cBus::writeReg8(uint8_t addr, uint8_t reg, uint8_t value) {
    return writeRegs(addr, reg, &value, 1);
}

Error I2cBus::writeRegs(uint8_t addr, uint8_t reg, const uint8_t* data, size_t len) {
    if (!data || !len || len >= I2C_BUFFER_LENGTH) return Error::InvalidArg;
    const BusLock lock(mutex_);
    if (!lock) return mutex_ ? Error::Timeout : Error::NotReady;
    if (!isReady()) return Error::NotReady;

    wire_->beginTransmission(addr);
    const bool queued = wire_->write(reg) == 1 && wire_->write(data, len) == len;
    // Finish even if buffering failed so TwoWire releases its own lock.
    const uint8_t err = wire_->endTransmission(true);
    return queued && err == 0 ? Error::None : Error::BusError;
}

Error I2cBus::scanStep(Scan& scan) {
    if (scan.done()) return Error::None;
    const BusLock lock(mutex_, 0);
    if (!lock) return mutex_ ? Error::Timeout : Error::NotReady;
    if (!isReady()) return Error::NotReady;

    const auto previousTimeout = wire_->getTimeOut();
    wire_->setTimeOut(5);
    const uint32_t started = micros();
    Error result = Error::None;
    for (unsigned i = 0; i < 8 && !scan.done(); ++i) {
        wire_->beginTransmission(scan.next_);
        const auto err = wire_->endTransmission(true);
        if (!err) {
            scan.addresses_[scan.count_++] = scan.next_;
        } else if (err != 2) { // A NACK is an empty address. Stop on bus errors.
            result = err == 5 ? Error::Timeout : Error::BusError;
            break;
        }
        ++scan.next_;
        if (micros() - started >= 2000u) break;
    }
    wire_->setTimeOut(previousTimeout);
    return result;
}

} // namespace krax
