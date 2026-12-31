#pragma once
#include <FS.h>
#include <cerrno>

constexpr int DT_REG = 1;
struct dirent {
    int d_type = DT_REG;
    const char* d_name = nullptr;
};
struct DIR {
    dirent item;
    size_t cursor = 0;
};
namespace fake {
inline DIR handle{};
inline bool directoryOpen = false, closeFail = false;
inline int failAt = -1;
inline unsigned listings = 0;
}

inline DIR* opendir(const char* path) {
    assert(!fake::directoryOpen && !strcmp(path, "/littlefs/addons"));
    if (!fake::fs.directory) { errno = ENOENT; return nullptr; }
    if (fake::fs.openError) { errno = EIO; return nullptr; }
    ++fake::listings;
    fake::directoryOpen = true;
    fake::handle.cursor = 0;
    return &fake::handle;
}

inline dirent* readdir(DIR* dir) {
    assert(fake::directoryOpen);
    if (static_cast<int>(dir->cursor) == fake::failAt) { errno = EIO; return nullptr; }
    const auto& files = fake::fs.files;
    if (dir->cursor >= files.size()) return nullptr;
    auto it = files.begin();
    std::advance(it, dir->cursor++);
    dir->item.d_name = it->first.c_str() + strlen("/addons/");
    return &dir->item;
}

inline int closedir(DIR*) {
    assert(fake::directoryOpen);
    fake::directoryOpen = false;
    return fake::closeFail ? -1 : 0;
}
