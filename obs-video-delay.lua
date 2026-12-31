-- Optional OBS helper. It only changes the scene explicitly chosen by the user.
-- Each built-in GPU delay is limited to 500 ms in its property UI.
obs = obslua
local scene_name = ""
local delay_ms = 5000
local prefix = "Stream Guard video delay "

function script_description()
    return "Optional Stream Guard video sync. Choose a dedicated nested scene containing all visuals. Adds GPU delay filters totalling 3–5 s. At 1080p60, 5 seconds may use about 2.5 GB of GPU memory. This does not censor video. Use Apply only after saving your scene collection."
end

function script_defaults(settings)
    obs.obs_data_set_default_int(settings, "delay_ms", 5000)
end

function script_update(settings)
    scene_name = obs.obs_data_get_string(settings, "scene")
    delay_ms = obs.obs_data_get_int(settings, "delay_ms")
end

local function remove_filters(source)
    for i = 1, 10 do
        local filter = obs.obs_source_get_filter_by_name(source, prefix .. i)
        if filter ~= nil then
            obs.obs_source_filter_remove(source, filter)
            obs.obs_source_release(filter)
        end
    end
end

local function apply_delay(properties, property)
    local source = obs.obs_get_source_by_name(scene_name)
    if source == nil then
        obs.script_log(obs.LOG_WARNING, "Choose a nested scene first.")
        return false
    end
    remove_filters(source)
    local remaining = math.max(3000, math.min(5000, delay_ms))
    for i = 1, 10 do
        if remaining <= 0 then break end
        local settings = obs.obs_data_create()
        local value = math.min(500, remaining)
        obs.obs_data_set_int(settings, "delay_ms", value)
        local filter = obs.obs_source_create_private("gpu_delay", prefix .. i, settings)
        obs.obs_data_release(settings)
        if filter == nil then
            remove_filters(source)
            obs.script_log(obs.LOG_ERROR, "Cannot create GPU delay filter. Changes rolled back.")
            obs.obs_source_release(source)
            return false
        end
        obs.obs_source_filter_add(source, filter)
        obs.obs_source_release(filter)
        remaining = remaining - value
    end
    obs.obs_source_release(source)
    obs.script_log(obs.LOG_INFO, "Video delay applied. Wait 5 seconds and verify A/V sync in a local recording.")
    return false
end

local function remove_delay(properties, property)
    local source = obs.obs_get_source_by_name(scene_name)
    if source ~= nil then
        remove_filters(source)
        obs.obs_source_release(source)
    end
    return false
end

function script_properties()
    local properties = obs.obs_properties_create()
    local list = obs.obs_properties_add_list(properties, "scene", "Dedicated nested scene",
                                            obs.OBS_COMBO_TYPE_LIST, obs.OBS_COMBO_FORMAT_STRING)
    obs.obs_property_list_add_string(list, "Choose a scene", "")
    local scenes = obs.obs_frontend_get_scenes()
    if scenes ~= nil then
        for _, source in ipairs(scenes) do
            local name = obs.obs_source_get_name(source)
            obs.obs_property_list_add_string(list, name, name)
        end
        obs.source_list_release(scenes)
    end
    obs.obs_properties_add_int(properties, "delay_ms", "Match Stream Guard delay (ms)", 3000, 5000, 1000)
    obs.obs_properties_add_button(properties, "apply", "Apply video delay", apply_delay)
    obs.obs_properties_add_button(properties, "remove", "Remove Stream Guard filters", remove_delay)
    return properties
end
