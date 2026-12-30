#include "vm/KraxVm.hpp"
#include "vm/AddonStoreFile.hpp"
#include "core/MemoryStats.hpp"
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
#if defined(_WIN32)
#include <fcntl.h>
#include <io.h>
#endif

namespace krax {
void recordVmLoad(bool, uint32_t, uint32_t, uint32_t, uint8_t) {}
void clearVmLoad() {}
uint32_t currentFreeHeap() { return 128000; }

namespace vm {
void KraxVm::releaseAllHardware(ui::UiHost&) {}
Value KraxVm::dispatchHardware(ui::UiHost&, uint16_t, const Value*, uint8_t) {
    // The test suite never exercises device peripherals.
    std::abort();
}
} // namespace vm
} // namespace krax

namespace {
using namespace krax;
using namespace krax::vm;

uint32_t readWord() {
    uint8_t bytes[4]{};
    assert(fread(bytes, 1, 4, stdin) == 4);
    return bytes[0] | (uint32_t(bytes[1]) << 8) | (uint32_t(bytes[2]) << 16) | (uint32_t(bytes[3]) << 24);
}

void field(const char* value) {
    putchar('|');
    while (*value) printf("%02x", static_cast<unsigned char>(*value++));
}

void snapshot(KraxVm& vm) {
    if (vm.hasError()) {
        printf("error %s\n", vm.errorMsg());
        return;
    }
    const auto& dl = vm.displayList();
    printf("%u,%d,%d,%u,%d", unsigned(vm.peakGas()), int(vm.stopRequested()),
           int(vm.keepAwake()), unsigned(dl.count), int(dl.qrMask != 0));
    for (size_t i = 0; i < dl.count; ++i) {
        const auto& c = dl.cmds[i];
        if (c.op == DrawOp::Qr) {
            if (c.p1 < 0) field("");
            else {
                assert(size_t(c.p1) < kKbcMaxDrawQrCodes && (dl.qrMask & (1u << c.p1)));
                const auto& qr = dl.qr[c.p1];
                assert(qr.code.modules == qr.modules && qr.code.size >= 21);
                field(qr.payload);
            }
        }
        if (c.textOff == 0xFFFFu) continue;
        assert(c.textOff < dl.textUsed);
        field(dl.textPool + c.textOff);
        if (c.op == DrawOp::Hero || c.op == DrawOp::Card) {
            assert(c.p1 >= 0 && c.p1 < dl.textUsed);
            field(dl.textPool + c.p1);
        }
    }
    size_t count = 0;
    const auto* hints = vm.customFooterHints(count);
    for (size_t i = 0; i < count; ++i) {
        field(hints[i].key);
        field(hints[i].label);
    }
    putchar('\n');
}

void run(KraxVm& vm, const std::vector<uint8_t>& code, uint32_t mode, uint32_t events) {
    ui::UiHost host;
    AddonStoreFile::data.clear();
    assert(vm.load(code.data(), code.size(), "fixture"));
    assert(vm.isLoaded() && !vm.isMounted() && !vm.hasError() && !vm.debug.session);
    hostTimeUs = UINT32_MAX - 1000;
    hostStepUs = mode == 2 ? KraxVm::kHookBudgetUs / 2 : 0;
    if (mode == 1) {
        vm.debug.session = 4;
        vm.debug.step = true;
    }
    for (uint32_t i = 0; i < events; ++i) {
        const uint32_t event = readWord();
        host.clock = readWord();
        if (i == 0) {
            assert(event == 0);
            vm.mount(host);
            assert(!vm.mount(host));
            assert(!vm.load(code.data(), code.size(), "other"));
            assert(!vm.loadFromFile("missing", "other") && vm.isMounted());
            assert(!strcmp(vm.slug(), "fixture"));
        } else if (event == 1) {
            vm.tick(host, host.clock);
        } else {
            ui::InputAction action;
            action.kind = event == 2 ? ui::ActionKind::Select : ui::ActionKind::Char;
            if (event == 3) action.ch = 'z';
            action.repeat = event == 4;
            vm.dispatchAction(host, action);
        }
        unsigned stops = 0;
        while (vm.debug.paused) {
            assert(mode == 1 && ++stops < 4096);
            char value[96]{};
            assert(!vm.readDebugSlot(true, UINT16_MAX, value, sizeof(value)));
            // Debugger latency must never consume the running hook's time.
            hostTimeUs += 5000000;
            vm.debug.resume = true;
            vm.debug.step = true;
            vm.tick(host, host.clock);
        }
        snapshot(vm);
    }
    vm.unload();
    assert(!vm.isLoaded() && !vm.isMounted() && !vm.debug.paused && !vm.keepAwake());
}

} // namespace

int main() {
#if defined(_WIN32)
    _setmode(_fileno(stdin), _O_BINARY);
#endif
    // Reuse one instance to catch stale state between consecutive programs.
    KraxVm vm;
    const uint32_t fixtures = readWord();
    for (uint32_t i = 0; i < fixtures; ++i) {
        const uint32_t mode = readWord(), count = readWord(), size = readWord();
        assert(count && size && size <= kKbcMaxFileSize);
        std::vector<uint8_t> bytes(size);
        assert(fread(bytes.data(), 1, size, stdin) == size);
        run(vm, bytes, mode, count);
    }
    assert(getchar() == EOF);
}
