// Model Manager - compat layer: small replacements for things Crests of Courage kept in other
// modules (toasts, logging, multiplayer-only heaps). Phase 3 will replace colors_invalidate_self.

#include "mm.hpp"
#include "print.hpp"

#include "mods/service.hpp"
#include "mods/svc/host.h"
#include "mods/svc/log.hpp"
#include "mods/svc/ui.h"

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <mutex>
#include <string>

class JKRHeap;

// ---- multiplayer-only heaps: not used by the local model path; models.cpp copes with nullptr ----
JKRHeap* private_arc_heap_peek() { return nullptr; }
JKRHeap* private_arc_heap() { return nullptr; }
JKRHeap* private_model_heap() { return nullptr; }
JKRHeap* private_model_heap_peek() { return nullptr; }

void colors_invalidate_self() {}
void coop_debug_force_transform() {}

void coop_toast(const char* title, const char* body) {
    if (svc_ui == nullptr) return;
    const auto esc = [](const char* in) {
        std::string out;
        for (const char* c = in != nullptr ? in : ""; *c != '\0'; ++c) {
            switch (*c) {
            case '&': out += "&amp;"; break;
            case '<': out += "&lt;"; break;
            case '>': out += "&gt;"; break;
            case '"': out += "&quot;"; break;
            default: out.push_back(*c); break;
            }
        }
        return out;
    };
    const std::string t = esc(title);
    const std::string b = esc(body);
    UiToastDesc desc = UI_TOAST_DESC_INIT;
    desc.title_rml = t.c_str();
    desc.body_rml = b.c_str();
    desc.duration_ms = 5000;
    svc_ui->push_toast(mod_ctx, &desc);
}

// ---- own log file: <data dir>/model-manager.log (the previous run is kept as .prev) -------------

namespace {

std::mutex s_logMutex;
FILE* s_logFile = nullptr;
bool s_logTried = false;
long s_logBytes = 0;
std::filesystem::path s_logPath;
const long kLogMax = 2L * 1024 * 1024;
const auto s_logStart = std::chrono::steady_clock::now();

void open_log(bool keepPrevious) {
    namespace fs = std::filesystem;
    if (s_logFile != nullptr) {
        std::fclose(s_logFile);
        s_logFile = nullptr;
    }
    std::error_code ec;
    if (keepPrevious && fs::exists(s_logPath, ec)) {
        fs::path prev = s_logPath;
        prev += ".prev";
        fs::remove(prev, ec);
        fs::rename(s_logPath, prev, ec);
    }
#if defined(_WIN32)
    s_logFile = _wfopen(s_logPath.c_str(), L"wb");
#else
    s_logFile = std::fopen(s_logPath.c_str(), "wb");
#endif
    s_logBytes = 0;
}

}  // namespace

bool coop_dev_logging() {
    return false;
}

void coop_log_capture(char level, const std::string& message) {
    std::lock_guard<std::mutex> lock(s_logMutex);
    if (!s_logTried) {
        s_logTried = true;
        if (svc_host != nullptr && SERVICE_HAS(svc_host, HostService, data_dir)) {
            const char* dir = nullptr;
            if (svc_host->data_dir(mod_ctx, &dir) == MOD_OK && dir != nullptr) {
                s_logPath = std::filesystem::u8path(dir) / "model-manager.log";
                open_log(true);
            }
        }
    }
    if (s_logFile == nullptr) return;
    if (s_logBytes > kLogMax) open_log(true);
    if (s_logFile == nullptr) return;
    const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - s_logStart).count();
    const int n = std::fprintf(s_logFile, "[%9.1f] %c %s\n", secs, level, message.c_str());
    if (n > 0) s_logBytes += n;
    std::fflush(s_logFile);
}
