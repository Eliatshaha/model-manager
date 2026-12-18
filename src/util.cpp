// Trimmed from Crests of Courage's util.cpp (MIT).
#include "util.hpp"

#include "mods/service.hpp"
#include "mods/svc/config.h"

#include <cctype>

bool cfg_bool(ConfigVarHandle var, bool fallback) {
    bool v = fallback;
    if (var == 0 || svc_config == nullptr || svc_config->get_bool(mod_ctx, var, &v) != MOD_OK) {
        return fallback;
    }
    return v;
}

int64_t cfg_int(ConfigVarHandle var, int64_t fallback) {
    int64_t v = fallback;
    if (var == 0 || svc_config == nullptr || svc_config->get_int(mod_ctx, var, &v) != MOD_OK) {
        return fallback;
    }
    return v;
}

std::string cfg_string(ConfigVarHandle var, const char* fallback) {
    if (var == 0 || svc_config == nullptr) return fallback;
    size_t length = 0;
    svc_config->get_string(mod_ctx, var, nullptr, 0, &length);
    if (length == 0) return fallback;
    std::string buffer(length + 1, '\0');
    size_t written = 0;
    if (svc_config->get_string(mod_ctx, var, buffer.data(), buffer.size(), &written) != MOD_OK) {
        return fallback;
    }
    buffer.resize(written);
    return buffer;
}

std::filesystem::path path_ci(const std::filesystem::path& p) {
    std::error_code ec;
    if (std::filesystem::exists(p, ec)) return p;
    std::filesystem::path cur;
    for (const std::filesystem::path& part : p) {
        const std::filesystem::path next = cur.empty() ? part : cur / part;
        if (std::filesystem::exists(next, ec)) {
            cur = next;
            continue;
        }
        std::string want = path_text(part);
        for (char& c : want) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        bool found = false;
        const std::filesystem::path dir = cur.empty() ? std::filesystem::path(".") : cur;
        for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
            std::string have = path_text(entry.path().filename());
            for (char& c : have) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            if (have == want) {
                cur = entry.path();
                found = true;
                break;
            }
        }
        if (!found) return p;
    }
    return cur;
}
