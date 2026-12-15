#pragma once

#include <cstdint>
#include <memory>
#include <string>

#include "dong.h"
#include "dong_drawlist.h"
#include "../render/text_renderer_mode.hpp"

namespace dong::dom {
class Manager;
class EventDispatcher;
class FocusManager;
}

namespace dong::script {
class ScriptEngine;
class ScriptHostBridge;
}

namespace dong::world {
class WorldTextManager;
class DecalManager;
class WorldOverlayManager;
}

namespace dong {

class DongContext;

// Platform-agnostic "View" used by dong_engine_*.
// This is the single source of truth for DOM/Layout/Script + command generation.
class EngineView {
public:
    EngineView(uint32_t width, uint32_t height,
               std::shared_ptr<DongContext> shared_context = nullptr);

    // Create a view that shares another view's ScriptEngine (multi-view shared script).
    // Raw-pointer overload requires caller to ensure shared_script_engine outlives this view.
    EngineView(uint32_t width, uint32_t height,
               dong::script::ScriptEngine* shared_script_engine,
               std::shared_ptr<DongContext> shared_context = nullptr);

    // Preferred overload: shares reference-counted ownership of ScriptEngine so views
    // may be destroyed in any order without UAF.
    EngineView(uint32_t width, uint32_t height,
               std::shared_ptr<dong::script::ScriptEngine> shared_script_engine,
               std::shared_ptr<DongContext> shared_context = nullptr);

    ~EngineView();

    EngineView(const EngineView&) = delete;
    EngineView& operator=(const EngineView&) = delete;

    bool loadHTML(const char* html);
    void resize(uint32_t width, uint32_t height);

    // Enable GPU path for command generation + (optionally) backend execution.
    bool setGPU(void* gpu_device, void* window);

    // Resource root for resolving relative assets/scripts.
    void setResourceRoot(const char* root);

    // Optional: inject platform plugin vtable (video, etc.).
    void setPlugin(const dong_plugin_vtable_t* plugin, void* plugin_user);

    // Drive one frame: update script/layout and (if needed) rebuild GPUCommandList.
    bool tick();


    bool isInitialized() const;

    // Cursor query (CSS cursor name; valid until next tick).
    const char* getCursorAt(int32_t x, int32_t y);

    // Input
    void sendMouseMove(int32_t x, int32_t y);

    void sendMouseButton(int32_t button, bool pressed);
    void sendMouseWheel(float delta_x, float delta_y);
    void sendKey(uint32_t key_code, bool pressed);
    void sendText(const char* text);
    void sendTextEditing(const char* text, int32_t cursor, int32_t selection_length);

    // Spatial navigation: move focus in a direction. Returns true if focus moved.
    bool focusNav(int dir);

    // Gamepad button input. Returns true if handled.
    bool sendGamepadButton(int32_t gamepad_id, int button, bool pressed);

    // URL fragment management for :target pseudo-class
    void setCurrentFragment(const std::string& fragment);

    // tsfg Script Engine
    bool loadTsfgModule(const char* module_path, const char* aot_path = nullptr);
    bool loadTsfgBytecode(const char* module_name, const uint8_t* bytecode_ptr, size_t bytecode_len);
    bool loadTsfgStaticModule(const char* module_slug);
    bool hotReloadTsfgBytecode(const char* module_name, const uint8_t* bytecode_ptr, size_t bytecode_len);
    bool completeAsyncFetch(uint32_t req_id, int32_t status_code, const char* body, size_t body_len, const char* error_msg = nullptr);
    bool callTsfg(const char* export_name,
                  const dong_script_arg_t* args,
                  uint32_t argc,
                  int64_t* out_i64_result);
    uint64_t getGcAllocCount() const;
    int32_t getLastTsfgTrap() const;
    bool getLastTsfgTrapInfo(dong_tsfg_trap_info_t& out_info) const;
    std::string getLastTsfgError() const;
    std::string exportTsfgProfileJson() const;
    void setHostEventCallback(dong_host_event_callback_t callback, void* user_data);

    // tsfg Signed `.tpak`, Quiescent Batch Hot-Reload & Host Allocator Delegation
    bool setTsfgTpakPublicKey(const uint8_t* pubkey32);
    bool setTsfgTpakBaseHash(const uint8_t* base_hash32);
    bool mountTsfgTpak(const uint8_t* tpak_ptr, size_t tpak_len, uint64_t* out_epoch);
    bool mountTsfgTpakFile(const char* tpak_path, uint64_t* out_epoch);
    bool rollbackTsfgTpak(uint64_t* out_epoch);
    bool getTsfgTpakStatus(dong_tsfg_tpak_status_t& out_status) const;
    bool hasPendingTsfgHotReload() const;
    bool commitPendingTsfgHotReload(dong_tsfg_hot_reload_stats_t* out_stats);
    bool discardPendingTsfgHotReload();
    bool setTsfgAllocator(const dong_tsfg_allocator_t* allocator);

    // Set a name for this view (used by getView(name) in TypeScript).
    void setViewName(const char* name);

    // Get the raw or shared ScriptEngine pointer (for sharing with other views).
    dong::script::ScriptEngine* getScriptEngine() const;
    std::shared_ptr<dong::script::ScriptEngine> getSharedScriptEngine() const;

    // Internal C++ subsystem accessors (used by unit tests and Core integrations).
    dong::dom::Manager* getDOMManager() const;
    dong::dom::EventDispatcher* getEventDispatcher() const;
    dong::dom::FocusManager* getFocusManager() const;
    dong::script::ScriptHostBridge* getScriptHostBridge() const;

    // Rendering
    const void* getCommandList() const;
    const dong_draw_cmd_t* getDrawListCommands(uint32_t* out_count);
    bool getDrawListTextureInfo(uint32_t image_id, dong_drawlist_texture_info_t* out_info) const;
    bool setDrawListImageDimensions(uint32_t image_id, uint32_t width, uint32_t height);
    const char* getDrawListFontPath(uint32_t font_id) const;
    bool rasterizeGlyphBitmap(uint32_t font_id,
                              uint32_t glyph_id,
                              float font_size_px,
                              uint8_t* out_buf,
                              uint32_t out_cap,
                              dong_glyph_bitmap_info_t* out_info) const;
    void invalidateCommands();

    // Shared context bound to this view
    std::shared_ptr<DongContext> getContext() const;

    // Per-engine world-space managers (owned by EngineView::Impl; shared_ptr for safe C-handle weak refs)
    std::shared_ptr<world::WorldTextManager> getWorldTextManager() const;
    std::shared_ptr<world::DecalManager> getDecalManager() const;
    std::shared_ptr<world::WorldOverlayManager> getWorldOverlayManager() const;

    // Text renderer mode configuration
    void setTextRendererMode(render::TextRendererMode mode);
    render::TextRendererMode getTextRendererMode() const;

    // DevTools Diagnostics & Live Inspector (Priority 1.2)
    void getDevtoolsStats(dong_devtools_frame_stats_t& out_stats) const;
    uint64_t hitTestNodeId(int32_t x, int32_t y);
    bool inspectNodeJson(uint64_t node_id, std::string& out_json);
    bool devtoolsSetInlineStyle(uint64_t node_id, const char* prop, const char* value);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// Internal bridge from opaque C handle dong_engine_t* to its owning EngineView*.
EngineView* getEngineView(dong_engine_t* engine);

} // namespace dong
