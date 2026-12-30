#pragma once

#include <cstddef>
#include <cstdio>
#include <cstring>

namespace krax::vm {

inline bool validSlug(const char* s) {
    if (!s || !s[0] || !s[1]) return false;
    for (size_t i = 0; s[i]; ++i) {
        const char c = s[i];
        if (i >= 40 || !((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
                         (i && (c == '-' || c == '_')))) return false;
    }
    return true;
}

inline bool addonSlug(const char* path, char (&slug)[41]) {
    if (!path) return false;
    const char* slash = strrchr(path, '/');
    const char* name = slash ? slash + 1 : path;
    const size_t n = strlen(name);
    if (n < 6 || n > 44 || strcmp(name + n - 4, ".kbc")) return false;
    memcpy(slug, name, n - 4);
    slug[n - 4] = '\0';
    return validSlug(slug);
}

inline void addonPath(char (&path)[64], const char* slug, const char* ext = "kbc") {
    snprintf(path, sizeof(path), "/addons/%.40s.%.8s", slug, ext);
}

} // namespace krax::vm
