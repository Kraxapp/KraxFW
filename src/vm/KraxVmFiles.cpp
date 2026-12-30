#include "KraxVm.hpp"
#include "vm/AddonStoreFile.hpp"
#include "vm/KbcFile.hpp"
#include <cstring>
#include <new>
#include <utility>

namespace krax::vm {

bool KraxVm::loadFromFile(const char* path, const char* slug) {
    if (isMounted()) return false;
    unload();
    KbcFile file;
    if (const char* reason = file.read(path)) {
        setError(reason);
        return false;
    }
    return install(std::move(file.bytes), file.size, slug);
}

Value KraxVm::dispatchStore(uint16_t sysId, const Value* args, uint8_t argc) {
    auto arg = [&](uint8_t idx) -> Value {
        return idx < argc ? args[idx] : Value::nil();
    };

    const bool read = sysId == KbcSys::StoreGet;
    const Value missing = read ? (argc >= 2 ? arg(1) : Value::nil()) : Value::boolean(false);
    if (!store_) store_.reset(new (std::nothrow) AddonStore);
    if (!store_) return missing;

    AddonStoreFile file(slug_);
    char key[AddonStore::kKeyBytes + 1]{};
    char val[AddonStore::kValueBytes + 1]{};
    if (arg(0).type == Value::StrRef && strlen(resolveStr(arg(0))) >= sizeof(key)) return missing;
    valueToStr(arg(0), key, sizeof(key));
    if (read) return store_->get(file, key, val) ? allocDynStr(val) : missing;
    if (arg(1).type == Value::Nil) return Value::boolean(store_->set(file, key, nullptr));
    if (arg(1).type == Value::StrRef && strlen(resolveStr(arg(1))) >= sizeof(val)) return missing;
    valueToStr(arg(1), val, sizeof(val));
    return Value::boolean(store_->set(file, key, val));
}

} // namespace krax::vm
