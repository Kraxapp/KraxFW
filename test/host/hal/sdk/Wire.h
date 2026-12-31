#pragma once

#include <Arduino.h>
#include <freertos/semphr.h>
#include <deque>
#include <vector>

inline constexpr size_t I2C_BUFFER_LENGTH = 128;

// Minimal TCA8418 interrupt/FIFO and BMI270 register model. A failed transfer
// can consume a FIFO byte, just as a lost reply would on the physical bus.
struct TwoWire {
    bool beginOk = true, started = false, missing = false, loseRead = false;
    bool overflowDuringRead = false, unlocked = false;
    int failWriteAt = -1, adjustReadSize = 0, readLimit = -1;
    bool allPresent = false;
    unsigned probeCostUs = 0;
    uint8_t probeError = 0;
    uint8_t onClear = 0, address = 0;
    uint16_t timeout = 0;
    unsigned begins = 0, probes = 0, transactions = 0, initBytes = 0;
    uint8_t tca[256]{}, bmi[256]{}, codec[256]{};
    bool codecPresent = false;
    int codecWrites = 0, codecFailAt = -1;
    int imuWrites = 0, imuFailAt = -1;
    unsigned imuResets = 0;
    std::deque<uint8_t> fifo, reply;
    std::vector<uint8_t> tx;

    bool begin(int sda, int scl, uint32_t hz) {
        assert((sda == 8 && scl == 9 && hz == 400000) || (sda == 2 && scl == 1 && hz == 100000));
        ++begins;
        return started = beginOk;
    }
    void end() { started = false; }
    void setTimeOut(uint16_t ms) { timeout = ms; }
    uint16_t getTimeOut() const { return timeout; }
    void key(uint8_t raw) {
        if (fifo.size() == 10) {
            if ((tca[1] & 0x28) == 0x28) tca[2] |= 8;
            fifo.pop_front();
        }
        fifo.push_back(raw);
        tca[2] |= 1;
        if (!fake::irq && fake::interrupt) fake::interrupt(fake::handler);
        fake::irq = true;
    }
    void beginTransmission(uint8_t addr) {
        assert(started);
        if (!fake::locks) unlocked = true;
        address = addr;
        tx.clear();
        ++transactions;
    }
    size_t write(uint8_t byte) {
        if (static_cast<int>(tx.size()) == failWriteAt) return 0;
        tx.push_back(byte);
        return 1;
    }
    size_t write(const uint8_t* data, size_t length) {
        size_t n = 0;
        while (n < length && write(data[n])) ++n;
        return n;
    }
    uint8_t endTransmission(bool stop) {
        if (tx.empty()) {
            ++probes;
            fake::us += probeCostUs;
            if (probeError || allPresent) return probeError;
        }
        if (address == 0x18 && codecPresent && !missing) {
            if (stop && tx.size() == 2) {
                if (codecWrites++ == codecFailAt) return 2;
                codec[tx[0]] = tx[1];
            }
            return 0;
        }
        if (missing || (address != 0x34 && address != 0x69)) return 2;
        if (!stop || tx.size() < 2) return 0;
        const auto reg = tx[0];
        if (address == 0x69) {
            if (imuWrites++ == imuFailAt) return 2;
            if (reg == 0x7E && tx[1] == 0xB6) {
                ++imuResets;
                initBytes = 0;
                bmi[0x7D] = 0;
            }
            if (reg == 0x5E) {
                const auto offset = ((bmi[0x5C] << 4) + bmi[0x5B]) * 2u;
                assert(offset == initBytes && tx.size() <= 17);
                initBytes += static_cast<unsigned>(tx.size() - 1);
            } else {
                memcpy(bmi + reg, tx.data() + 1, tx.size() - 1);
            }
        } else if (reg == 2) {
            if (onClear) {
                key(onClear);
                onClear = 0;
            }
            tca[2] &= ~tx[1];
            fake::irq = tca[2] != 0;
        } else {
            tca[reg] = tx[1];
        }
        return 0;
    }
    size_t requestFrom(uint8_t addr, size_t size, bool stop) {
        assert(stop && addr == address && tx.size() == 1);
        reply.clear();
        const auto reg = tx.front();
        if (address == 0x34 && reg == 4) {
            reply.push_back(fifo.empty() ? 0 : fifo.front());
            if (!fifo.empty()) fifo.pop_front();
            if (overflowDuringRead) {
                tca[2] |= 8;
                overflowDuringRead = false;
            }
            if (loseRead) {
                loseRead = false;
                return 0;
            }
        } else if (address == 0x34 && reg == 3) {
            reply.push_back(static_cast<uint8_t>(fifo.size()));
        } else {
            const auto* src = (address == 0x69 ? bmi : address == 0x18 ? codec : tca) + reg;
            const size_t count = static_cast<size_t>(static_cast<int>(size) + adjustReadSize);
            assert(reg + count <= 256);
            reply.insert(reply.end(), src, src + count);
        }
        return reply.size();
    }
    int available() { return readLimit == 0 ? 0 : static_cast<int>(reply.size()); }
    int read() {
        if (!available()) return -1;
        if (readLimit > 0) --readLimit;
        const auto value = reply.front();
        reply.pop_front();
        return value;
    }
};

inline TwoWire Wire, Wire1;
