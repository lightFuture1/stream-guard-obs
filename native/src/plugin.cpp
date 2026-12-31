#include "engine.hpp"
#include "disposer.hpp"
#include "version.hpp"
#include <obs-module.h>
#include <obs-frontend-api.h>

OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE("stream-guard", "en-US")
MODULE_EXPORT const char *obs_module_description(void) { return "Local delayed RU/EN speech moderation for individual OBS audio sources"; }
MODULE_EXPORT const char *obs_module_name(void) { return "Stream Guard"; }
MODULE_EXPORT const char *obs_module_author(void) { return "Stream Guard contributors"; }

namespace {
HMODULE module_handle = nullptr;
bool frontend_registered = false;
std::unique_ptr<sg::Disposer<sg::Engine>> disposer;
void retire(std::shared_ptr<sg::Engine> engine) { if (disposer) disposer->retire(std::move(engine)); }
struct State {
    obs_source_t *source = nullptr;
    std::shared_ptr<sg::Engine> engine;
    std::string signature, error;
    std::mutex config_lock;
    std::atomic<bool> format_fault{false};
    std::atomic<bool> hotkey_panic{false};
    obs_hotkey_id panic_key = OBS_INVALID_HOTKEY_ID;
    uint64_t last_timestamp = 0;
    uint32_t last_frames = 0;
    const sg::Engine *last_engine = nullptr;
};

sg::fs::path binary_path()
{
    std::wstring path(32768, 0);
    DWORD length = GetModuleFileNameW(module_handle, path.data(), (DWORD)path.size());
    if (!length || length == path.size()) throw std::runtime_error("Cannot locate plugin binary");
    path.resize(length);
    return sg::fs::path(path).parent_path();
}

sg::fs::path data_path()
{
    const char *path = obs_get_module_data_path(obs_current_module());
    if (!path) throw std::runtime_error("Cannot locate plugin data");
    return sg::fs::path(sg::wide(path));
}

void update(void *pointer, obs_data_t *settings)
{
    auto state = static_cast<State *>(pointer);
    std::lock_guard<std::mutex> guard(state->config_lock);
    int delay = std::clamp((int)obs_data_get_int(settings, "delay"), 3, 5);
    bool context = obs_data_get_bool(settings, "context");
    bool profanity = obs_data_get_bool(settings, "profanity");
    bool demo = obs_data_get_bool(settings, "demo");
    unsigned languages = (obs_data_get_bool(settings, "language_ru") ? 1u : 0u) |
                         (obs_data_get_bool(settings, "language_en") ? 2u : 0u);
    std::string custom = obs_data_get_string(settings, "custom");
    std::string allowed = obs_data_get_string(settings, "allowed");
    std::string signature = std::to_string(delay) + (context ? "C" : "c") +
                            (profanity ? "P" : "p") + (demo ? "D" : "d") +
                            std::to_string(languages) + "\n" + custom + "\n--allow--\n" + allowed;
    auto current = std::atomic_load(&state->engine);
    bool panic = obs_data_get_bool(settings, "panic") || state->hotkey_panic.load();
    if (signature == state->signature && current) { current->panic(panic); return; }
    try {
        if (!languages) throw std::runtime_error(obs_module_text("ChooseLanguage"));
        obs_audio_info info{};
        if (!obs_get_audio_info(&info)) throw std::runtime_error("OBS audio subsystem is not initialized");
        auto data = data_path();
        sg::Rules rules;
        rules.file(data / "presets/risk-ru.txt");
        rules.file(data / "presets/risk-en.txt");
        if (context) rules.file(data / "presets/context.txt");
        if (profanity) rules.file(data / "presets/profanity.txt");
        if (demo) rules.file(data / "presets/demo.txt");
        rules.add(custom);
        rules.add(allowed, true);
        int channels = (int)get_audio_channels(info.speakers);
        auto engine = std::make_shared<sg::Engine>((int)info.samples_per_sec, channels, delay,
                        binary_path(), data, std::move(rules), [](const std::string &message) {
                            blog(LOG_INFO, "[Stream Guard] %s", message.c_str());
                        }, languages);
        engine->panic(panic);
        state->format_fault = false;
        state->signature = signature;
        state->error.clear();
        retire(std::atomic_exchange(&state->engine, std::move(engine)));
    } catch (const std::exception &error) {
        state->error = error.what();
        retire(std::atomic_exchange(&state->engine, std::shared_ptr<sg::Engine>()));
        blog(LOG_ERROR, "[Stream Guard] Filter muted: %s", error.what());
    }
}

void defaults(obs_data_t *settings)
{
    obs_data_set_default_int(settings, "delay", 5);
    obs_data_set_default_bool(settings, "context", false);
    obs_data_set_default_bool(settings, "profanity", false);
    obs_data_set_default_bool(settings, "demo", false);
    obs_data_set_default_bool(settings, "panic", false);
    obs_data_set_default_bool(settings, "language_ru", true);
    obs_data_set_default_bool(settings, "language_en", true);
    obs_data_set_default_string(settings, "custom", "");
    obs_data_set_default_string(settings, "allowed", "");
}

void panic_hotkey(void *pointer, obs_hotkey_id, obs_hotkey_t *, bool pressed)
{
    if (!pressed) return;
    auto state = static_cast<State *>(pointer);
    state->hotkey_panic = true;
    auto engine = std::atomic_load(&state->engine);
    if (engine) engine->panic(true);
}

void *create(obs_data_t *settings, obs_source_t *source)
{
    auto state = new State;
    state->source = source;
    update(state, settings);
    state->panic_key = obs_hotkey_register_source(source, "StreamGuard.Mute", obs_module_text("HotkeyMute"), panic_hotkey, state);
    return state;
}

void destroy(void *pointer)
{
    auto state = static_cast<State *>(pointer);
    if (state->panic_key != OBS_INVALID_HOTKEY_ID) obs_hotkey_unregister(state->panic_key);
    retire(std::atomic_exchange(&state->engine, std::shared_ptr<sg::Engine>()));
    delete state;
}

void silence(obs_audio_data *audio)
{
    for (size_t channel = 0; channel < MAX_AV_PLANES; ++channel)
        if (audio->data[channel]) memset(audio->data[channel], 0, audio->frames * sizeof(float));
}

obs_audio_data *filter_audio(void *pointer, obs_audio_data *audio)
{
    auto state = static_cast<State *>(pointer);
    auto engine = std::atomic_load(&state->engine);
    if (!engine) { silence(audio); return audio; }
    try {
        obs_audio_info info{};
        if (!obs_get_audio_info(&info) || (int)info.samples_per_sec != engine->sample_rate() ||
                (int)get_audio_channels(info.speakers) != engine->channels()) {
            engine->panic(true);
            if (!state->format_fault) blog(LOG_WARNING, "[Stream Guard] Audio format changed. Restart the filter.");
            state->format_fault = true;
            silence(audio);
            return audio;
        }
        float *planes[8]{};
        if (state->last_engine != engine.get()) { state->last_timestamp = 0; state->last_engine = engine.get(); }
        if (state->last_timestamp && audio->timestamp) {
            uint64_t expected = state->last_timestamp + (uint64_t)state->last_frames * 1000000000ULL / engine->sample_rate();
            uint64_t distance = audio->timestamp > expected ? audio->timestamp - expected : expected - audio->timestamp;
            if (distance > 250000000ULL) engine->resync();
        }
        state->last_timestamp = audio->timestamp;
        state->last_frames = audio->frames;
        for (int channel = 0; channel < engine->channels(); ++channel) planes[channel] = reinterpret_cast<float *>(audio->data[channel]);
        engine->process(planes, audio->frames);
    } catch (const std::exception &error) {
        engine->panic(true);
        silence(audio);
        blog(LOG_ERROR, "[Stream Guard] Audio muted: %s", error.what());
    }
    return audio;
}

bool restart(obs_properties_t *, obs_property_t *, void *pointer)
{
    auto state = static_cast<State *>(pointer);
    if (!state) return false;
    { std::lock_guard<std::mutex> guard(state->config_lock); state->signature.clear(); }
    state->hotkey_panic = false;
    obs_data_t *settings = obs_source_get_settings(state->source);
    obs_data_set_bool(settings, "panic", false);
    update(state, settings);
    obs_data_release(settings);
    return true;
}

bool refresh(obs_properties_t *, obs_property_t *, void *) { return true; }
bool mute_now(obs_properties_t *, obs_property_t *, void *pointer)
{
    if (pointer) panic_hotkey(pointer, OBS_INVALID_HOTKEY_ID, nullptr, true);
    return true;
}

obs_properties_t *properties(void *pointer)
{
    auto state = static_cast<State *>(pointer);
    auto properties = obs_properties_create();
    obs_properties_set_flags(properties, OBS_PROPERTIES_DEFER_UPDATE);
    obs_properties_add_text(properties, "help", obs_module_text("Help"), OBS_TEXT_INFO);
    obs_properties_add_bool(properties, "language_ru", obs_module_text("LanguageRU"));
    obs_properties_add_bool(properties, "language_en", obs_module_text("LanguageEN"));
    obs_properties_add_int_slider(properties, "delay", obs_module_text("Delay"), 3, 5, 1);
    obs_properties_add_bool(properties, "context", obs_module_text("Context"));
    obs_properties_add_bool(properties, "profanity", obs_module_text("Profanity"));
    obs_properties_add_bool(properties, "demo", obs_module_text("Demo"));
    obs_properties_add_text(properties, "custom", obs_module_text("Custom"), OBS_TEXT_MULTILINE);
    obs_properties_add_text(properties, "allowed", obs_module_text("Allowed"), OBS_TEXT_MULTILINE);
    obs_properties_add_bool(properties, "panic", obs_module_text("Panic"));
    obs_properties_add_button(properties, "mute_now", obs_module_text("MuteNow"), mute_now);
    std::string status = "Stream Guard";
    if (state) {
        auto engine = std::atomic_load(&state->engine);
        if (engine) {
            auto stats = engine->stats();
            double warmup = std::max(0.0, engine->delay_seconds() - (double)stats.input_frames / engine->sample_rate());
            status = obs_module_text(stats.fault || stats.panic ? "StatusMuted" : !stats.ready ? "StatusLoading" : warmup > 0 ? "StatusWarmup" : "StatusActive");
            status += " | " + std::string(obs_module_text("Matches")) + ": " + std::to_string(stats.hits);
            status += " | " + std::string(obs_module_text("Rules")) + ": " + std::to_string(stats.rule_count);
            status += " | " + std::string(obs_module_text("Queue")) + ": " + std::to_string((double)stats.queued_frames / engine->sample_rate()) + " s";
            if (warmup > 0) status += " | " + std::string(obs_module_text("Remaining")) + ": " + std::to_string(warmup) + " s";
            status += " | " + std::string(obs_module_text("Resets")) + ": " + std::to_string(stats.resets);
            status += " | " + std::string(obs_module_text("Late")) + ": " + std::to_string(stats.late_hits);
            if (stats.fault) status += "\n" + stats.message;
        } else { std::lock_guard<std::mutex> guard(state->config_lock); status = std::string(obs_module_text("StatusMuted")) + " | " + state->error; }
    }
    obs_properties_add_text(properties, "status", status.c_str(), OBS_TEXT_INFO);
    obs_properties_add_button(properties, "refresh", obs_module_text("Refresh"), refresh);
    obs_properties_add_button(properties, "restart", obs_module_text("Restart"), restart);
    return properties;
}

const char *name(void *) { return obs_module_text("FilterName"); }

void frontend_event(enum obs_frontend_event event, void *)
{
    if (event != OBS_FRONTEND_EVENT_FINISHED_LOADING) return;
    try {
        if (!sg::fs::exists(data_path() / "auto-attach.flag")) return;
        char *config_path = obs_module_config_path("auto-attached-v2.flag");
        if (!config_path) return;
        sg::fs::path marker(sg::wide(config_path));
        bfree(config_path);
        if (sg::fs::exists(marker)) return;
        unsigned attached = 0, eligible = 0;
        for (uint32_t slot = 0; slot < MAX_CHANNELS; ++slot) {
            obs_source_t *source = obs_get_output_source(slot);
            if (!source) continue;
            const char *id = obs_source_get_unversioned_id(source);
            if (id && (!strcmp(id, "wasapi_input_capture") || !strcmp(id, "wasapi_output_capture"))) {
                ++eligible;
                bool exists = false;
                obs_source_enum_filters(source, [](obs_source_t *, obs_source_t *filter, void *data) {
                    if (!strcmp(obs_source_get_unversioned_id(filter), "stream_guard_audio_filter_v2")) *static_cast<bool *>(data) = true;
                }, &exists);
                if (!exists) {
                    obs_source_t *filter = obs_source_create_private("stream_guard_audio_filter_v2", "Stream Guard", nullptr);
                    if (filter) { obs_source_filter_add(source, filter); obs_source_release(filter); ++attached; }
                }
            }
            obs_source_release(source);
        }
        // The installer explicitly enables this one-time action. Never edit
        // scene JSON files or silently recreate filters the user later removes.
        if (eligible) {
            sg::fs::create_directories(marker.parent_path());
            if (attached) obs_frontend_save();
            std::ofstream(marker) << "Stream Guard " SG_VERSION " automatic setup completed\n";
        }
        blog(LOG_INFO, "[Stream Guard] One-time setup attached %u filters to configured audio devices", attached);
    } catch (const std::exception &error) { blog(LOG_WARNING, "[Stream Guard] Automatic setup skipped: %s", error.what()); }
}

void attach_configured(void *)
{
    // This Tools action is explicit and repeatable; unlike first-launch setup
    // it does not depend on the installer flag or the one-time marker.
    unsigned attached = 0;
    for (uint32_t slot = 0; slot < MAX_CHANNELS; ++slot) {
        obs_source_t *source = obs_get_output_source(slot);
        if (!source) continue;
        const char *id = obs_source_get_unversioned_id(source);
        if (id && (!strcmp(id, "wasapi_input_capture") || !strcmp(id, "wasapi_output_capture"))) {
            bool exists = false;
            obs_source_enum_filters(source, [](obs_source_t *, obs_source_t *filter, void *data) {
                if (!strcmp(obs_source_get_unversioned_id(filter), "stream_guard_audio_filter_v2")) *static_cast<bool *>(data) = true;
            }, &exists);
            if (!exists) {
                obs_source_t *filter = obs_source_create_private("stream_guard_audio_filter_v2", "Stream Guard", nullptr);
                if (filter) { obs_source_filter_add(source, filter); obs_source_release(filter); ++attached; }
            }
        }
        obs_source_release(source);
    }
    if (attached) obs_frontend_save();
    blog(LOG_INFO, "[Stream Guard] Tools action attached %u filters", attached);
}
} // namespace

MODULE_EXPORT bool obs_module_load(void)
{
    disposer = std::make_unique<sg::Disposer<sg::Engine>>();
    obs_source_info info{};
    info.id = "stream_guard_audio_filter_v2";
    info.type = OBS_SOURCE_TYPE_FILTER;
    info.output_flags = OBS_SOURCE_AUDIO;
    info.get_name = name;
    info.create = create;
    info.destroy = destroy;
    info.get_defaults = defaults;
    info.get_properties = properties;
    info.update = update;
    info.filter_audio = filter_audio;
    obs_register_source(&info);
    blog(LOG_INFO, "[Stream Guard] Native local speech filter registered (v%s)", SG_VERSION);
    return true;
}

MODULE_EXPORT void obs_module_post_load(void) {
    obs_frontend_add_event_callback(frontend_event, nullptr);
    obs_frontend_add_tools_menu_item(obs_module_text("ToolsAttach"), attach_configured, nullptr);
    frontend_registered = true;
}
MODULE_EXPORT void obs_module_unload(void) {
    if (frontend_registered) obs_frontend_remove_event_callback(frontend_event, nullptr);
    frontend_registered = false;
    disposer.reset();
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH) module_handle = instance;
    return TRUE;
}
