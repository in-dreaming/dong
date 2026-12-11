#pragma once

#include "tsfg_runtime.h"

namespace dong::script {

// Register all auto-generated `dong_host_*` native callbacks (`DongHostBindings<ScriptEngine>`)
// once on `eng`. Requires `tsfg_engine_set_user_data(eng, script_engine)` to be set.
// Works identically in BOTH VM `.tbc` (`OP_CALL_HOST`) and AOT `hot-dll`/`.so`.
bool registerDongHostCallbacks(TsfgEngineHandle eng);

} // namespace dong::script
