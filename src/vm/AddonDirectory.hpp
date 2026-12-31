#pragma once

#include "AddonPaths.hpp"
#include "core/LittleFsMount.hpp"
#include <cerrno>
#include <cstdint>
#include <dirent.h>

namespace krax::vm {

struct AddonPage {
    size_t count = 0;
    size_t total = 0;
    const char* error = nullptr;
    size_t focus = SIZE_MAX;
};

// The Arduino File iterator opens every item, including unrelated saves,
// and presents an I/O failure as end of directory. Enumerate names on the
// mounted VFS instead. Never expose a partial page to a sync client.
template<class Visitor>
AddonPage readAddonPage(size_t offset, size_t limit, Visitor visit,
                        const char* filter = nullptr, const char* focus = nullptr) {
    if (!ensureLittleFsMounted()) return {0, 0, "littlefs_mount_failed"};

    char path[sizeof(kLittleFsRoot) + 8];
    snprintf(path, sizeof(path), "%s/addons", kLittleFsRoot);
    errno = 0;
    DIR* dir = opendir(path);
    if (!dir) return {0, 0, errno == ENOENT ? nullptr : "addon_list_failed"};

    AddonPage page{};
    for (;;) {
        errno = 0;
        const auto* entry = readdir(dir);
        if (!entry) {
            if (errno) page.error = "addon_list_failed";
            break;
        }
        char slug[41];
        if (entry->d_type != DT_REG || !addonSlug(entry->d_name, slug)) continue;
        if (filter && *filter && !strstr(slug, filter)) continue;
        if (focus && *focus && !strcmp(slug, focus)) page.focus = page.total;
        if (page.total++ < offset || page.count == limit) continue;
        page.error = visit(slug, page.count);
        if (page.error) break;
        ++page.count;
    }
    if (closedir(dir) != 0 && !page.error) page.error = "addon_list_failed";
    if (page.error) return {0, 0, page.error};
    return page;
}

} // namespace krax::vm
