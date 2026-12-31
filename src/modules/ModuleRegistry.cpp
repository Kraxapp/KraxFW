#include "ModuleRegistry.hpp"
#include <cstring>

namespace krax {

alignas(8) uint8_t ModuleRegistry::s_arena[ModuleRegistry::kArenaSize]{};
IModule* ModuleRegistry::s_active = nullptr;

size_t ModuleRegistry::totalCount() {
    return kEntryCount;
}

const ModuleEntry* ModuleRegistry::entryAt(size_t index) {
    return index < kEntryCount ? &kEntries[index] : nullptr;
}

size_t ModuleRegistry::countInCategory(Category cat, bool includeStubs) {
    size_t n = 0;
    for (size_t i = 0; i < kEntryCount; ++i) {
        if (kEntries[i].desc.category == cat && (includeStubs || !kEntries[i].desc.isStub)) {
            ++n;
        }
    }
    return n;
}

size_t ModuleRegistry::liveCountInCategory(Category cat) {
    return countInCategory(cat, false);
}

size_t ModuleRegistry::findByCategory(Category cat, size_t ordinal) {
    size_t seen = 0;
    for (size_t i = 0; i < kEntryCount; ++i) {
        if (kEntries[i].desc.category == cat) {
            if (seen == ordinal) return i;
            ++seen;
        }
    }
    return kEntryCount;
}

size_t ModuleRegistry::findById(const char* id) {
    if (!id) return kEntryCount;
    for (size_t i = 0; i < kEntryCount; ++i) {
        if (kEntries[i].desc.id && strcmp(kEntries[i].desc.id, id) == 0) {
            return i;
        }
    }
    return kEntryCount;
}

IModule* ModuleRegistry::constructActive(size_t index) {
    destroyActive();
    if (index >= kEntryCount) return nullptr;
    s_active = kEntries[index].construct(s_arena);
    return s_active;
}

void ModuleRegistry::destroyActive() {
    if (s_active) {
        s_active->~IModule();
        s_active = nullptr;
    }
}

IModule* ModuleRegistry::active() {
    return s_active;
}

} // namespace krax
