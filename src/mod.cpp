// Model Manager - phase 0: an empty mod that proves the build and the loader work.
// It only logs its version. Everything else arrives in later commits (see docs/extraction_map.md).

#include "mods/service.hpp"
#include "mods/svc/log.hpp"

DEFINE_MOD();
IMPORT_SERVICE(LogService, svc_log);

extern "C" {

MOD_EXPORT ModResult mod_initialize(ModError*) {
    mods::log::info("model_manager v{} loaded", MODEL_MANAGER_VERSION);
    return MOD_OK;
}

MOD_EXPORT ModResult mod_update(ModError*) {
    return MOD_OK;
}

MOD_EXPORT ModResult mod_shutdown(ModError*) {
    mods::log::info("model_manager shut down");
    return MOD_OK;
}

}
