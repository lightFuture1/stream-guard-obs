#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>
#include "json.hpp"
#include "vosk_api.h"

namespace sg {
using json = nlohmann::json;
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

inline std::wstring wide(const std::string &text)
{
    if (text.empty()) return {};
    int size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), (int)text.size(), nullptr, 0);
    if (!size) throw std::runtime_error("Invalid UTF-8 text");
    std::wstring result(size, 0);
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), (int)text.size(), result.data(), size);
    return result;
}

inline std::string utf8(const std::wstring &text)
{
    if (text.empty()) return {};
    int size = WideCharToMultiByte(CP_UTF8, 0, text.data(), (int)text.size(), nullptr, 0, nullptr, nullptr);
    std::string result(size, 0);
    WideCharToMultiByte(CP_UTF8, 0, text.data(), (int)text.size(), result.data(), size, nullptr, nullptr);
    return result;
}

inline std::vector<std::wstring> tokenize(const std::string &text)
{
    auto input = wide(text);
    std::wstring lower(input.size(), 0);
    if (!input.empty()) LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE,
                                    input.data(), (int)input.size(), lower.data(), (int)lower.size(), nullptr, nullptr, 0);
    std::vector<std::wstring> result;
    std::wstring token;
    for (wchar_t character : lower) {
        if (character == L'ё') character = L'е';
        WORD type = 0;
        GetStringTypeW(CT_CTYPE1, &character, 1, &type);
        if (type & (C1_ALPHA | C1_DIGIT)) token += character;
        else if (!token.empty()) { result.push_back(token); token.clear(); }
    }
    if (!token.empty()) result.push_back(token);
    return result;
}

struct Part { std::wstring text; bool prefix = false; };
using Rule = std::vector<Part>;
struct Span { int64_t start = 0, end = 0; };
struct Word { std::wstring text; double start = 0, end = 0; };

inline void add_span(std::vector<Span> &spans, Span addition)
{
    if (addition.end <= addition.start) return;
    spans.push_back(addition);
    std::sort(spans.begin(), spans.end(), [](const Span &a, const Span &b) { return a.start < b.start; });
    size_t count = 0;
    for (auto span : spans) {
        if (count && span.start <= spans[count - 1].end) spans[count - 1].end = std::max(spans[count - 1].end, span.end);
        else spans[count++] = span;
    }
    spans.resize(count);
}

class Rules {
public:
    std::vector<Rule> rules;
    std::vector<Rule> exceptions;
    void add(const std::string &text, bool allow = false)
    {
        std::istringstream input(text);
        for (std::string line; std::getline(input, line);) {
            line = line.substr(0, line.find('#'));
            std::istringstream items(line);
            Rule rule;
            for (std::string item; items >> item;) {
                bool prefix = item.back() == '*';
                auto parts = tokenize(item);
                for (size_t i = 0; i < parts.size(); ++i) rule.push_back({parts[i], prefix && i + 1 == parts.size()});
            }
            if (!rule.empty()) (allow ? exceptions : rules).push_back(std::move(rule));
        }
    }
    void file(const fs::path &path)
    {
        std::ifstream input(path, std::ios::binary);
        if (!input) throw std::runtime_error("Cannot read vocabulary: " + utf8(path.filename().wstring()));
        std::ostringstream text;
        text << input.rdbuf();
        add(text.str());
    }
    std::vector<Span> find(const json &result, int rate, int64_t offset = 0) const
    {
        std::vector<Word> words;
        auto key = result.contains("result") ? "result" : "partial_result";
        if (result.contains(key)) {
            for (const auto &item : result[key]) {
                for (const auto &token : tokenize(item.value("word", "")))
                    words.push_back({token, item.value("start", 0.0), item.value("end", 0.0)});
            }
        }
        std::vector<Span> cuts;
        auto matches = [&](const Rule &rule, size_t i) {
            if (i + rule.size() > words.size()) return false;
            for (size_t j = 0; j < rule.size(); ++j) {
                const auto &part = rule[j];
                const auto &word = words[i + j].text;
                if (part.prefix ? word.compare(0, part.text.size(), part.text) != 0 : word != part.text) return false;
            }
            return true;
        };
        std::vector<std::pair<size_t, size_t>> allowed;
        for (const auto &exception : exceptions)
            for (size_t i = 0; i + exception.size() <= words.size(); ++i)
                if (matches(exception, i)) allowed.emplace_back(i, i + exception.size());
        for (const auto &rule : rules) {
            if (rule.size() > words.size()) continue;
            for (size_t i = 0; i + rule.size() <= words.size(); ++i) {
                bool excluded = std::any_of(allowed.begin(), allowed.end(), [&](const auto &range) {
                    return range.first <= i && range.second >= i + rule.size();
                });
                if (matches(rule, i) && !excluded) add_span(cuts, {std::max<int64_t>(0, offset + (int64_t)std::floor((words[i].start - .25) * rate)),
                                          offset + (int64_t)std::ceil((words[i + rule.size() - 1].end + .35) * rate)});
            }
        }
        return cuts;
    }
};

class Vosk {
    HMODULE library = nullptr;
    template<typename T> T symbol(const char *name)
    {
        auto pointer = GetProcAddress(library, name);
        if (!pointer) throw std::runtime_error(std::string("Missing Vosk function: ") + name);
        return reinterpret_cast<T>(pointer);
    }
public:
    decltype(&vosk_model_new) model_new;
    decltype(&vosk_model_free) model_free;
    decltype(&vosk_model_find_word) model_find_word;
    decltype(&vosk_recognizer_new) recognizer_new;
    decltype(&vosk_recognizer_free) recognizer_free;
    decltype(&vosk_recognizer_set_words) set_words;
    decltype(&vosk_recognizer_set_partial_words) set_partial_words;
    decltype(&vosk_recognizer_accept_waveform) accept;
    decltype(&vosk_recognizer_result) result;
    decltype(&vosk_recognizer_partial_result) partial;
    decltype(&vosk_recognizer_final_result) final_result;
    explicit Vosk(const fs::path &directory)
    {
        library = LoadLibraryExW((directory / "libvosk.dll").c_str(), nullptr,
                                LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
        if (!library) throw std::runtime_error("Cannot load bundled libvosk.dll (Windows error " + std::to_string(GetLastError()) + ")");
        model_new = symbol<decltype(model_new)>("vosk_model_new");
        model_free = symbol<decltype(model_free)>("vosk_model_free");
        model_find_word = symbol<decltype(model_find_word)>("vosk_model_find_word");
        recognizer_new = symbol<decltype(recognizer_new)>("vosk_recognizer_new");
        recognizer_free = symbol<decltype(recognizer_free)>("vosk_recognizer_free");
        set_words = symbol<decltype(set_words)>("vosk_recognizer_set_words");
        set_partial_words = symbol<decltype(set_partial_words)>("vosk_recognizer_set_partial_words");
        accept = symbol<decltype(accept)>("vosk_recognizer_accept_waveform");
        result = symbol<decltype(result)>("vosk_recognizer_result");
        partial = symbol<decltype(partial)>("vosk_recognizer_partial_result");
        final_result = symbol<decltype(final_result)>("vosk_recognizer_final_result");
        symbol<decltype(&vosk_set_log_level)>("vosk_set_log_level")(-1);
    }
    ~Vosk() { if (library) FreeLibrary(library); }
};

inline std::string model_path(const fs::path &path)
{
    std::wstring name = fs::absolute(path).wstring();
    if (std::any_of(name.begin(), name.end(), [](wchar_t c) { return c > 127; })) {
        std::wstring short_name(32768, 0);
        DWORD length = GetShortPathNameW(name.c_str(), short_name.data(), (DWORD)short_name.size());
        if (!length || length >= short_name.size()) throw std::runtime_error("Vosk model path requires an ASCII directory");
        short_name.resize(length);
        name = std::move(short_name);
    }
    return utf8(name);
}

struct Models {
    std::shared_ptr<Vosk> api;
    std::vector<VoskModel *> models;
    Models(const fs::path &binary, const fs::path &data) : api(std::make_shared<Vosk>(binary))
    {
      try {
        for (const char *name : {"vosk-model-small-ru-0.22", "vosk-model-small-en-us-0.15"}) {
            auto path = data / "models" / name;
            if (!fs::exists(path / "am" / "final.mdl")) throw std::runtime_error("Bundled speech model is missing");
            auto model = api->model_new(model_path(path).c_str());
            if (!model) throw std::runtime_error("Cannot open bundled speech model");
            models.push_back(model);
        }
      } catch (...) {
        for (auto model : models) api->model_free(model);
        throw;
      }
    }
    ~Models() { for (auto model : models) api->model_free(model); }
};

inline std::shared_ptr<Models> shared_models(const fs::path &binary, const fs::path &data)
{
    static std::mutex lock;
    static std::weak_ptr<Models> cached;
    std::lock_guard<std::mutex> guard(lock);
    auto models = cached.lock();
    if (!models) { models = std::make_shared<Models>(binary, data); cached = models; }
    return models;
}

struct Stats {
    bool ready = false, fault = false, panic = false;
    uint64_t hits = 0, late_hits = 0, unreviewed_frames = 0, resets = 0;
    int64_t input_frames = 0, reviewed_frames = 0, queued_frames = 0;
    size_t rule_count = 0, unknown_exact_tokens = 0;
    std::string message = "Loading local speech models";
};

class Engine {
    struct Packet { int64_t start; uint64_t generation; std::vector<int16_t> mono; };
    int rate_, channels_;
    int64_t delay_, capacity_;
    std::vector<std::vector<float>> ring_;
    std::mutex state_lock_, queue_lock_;
    std::condition_variable queue_signal_;
    std::deque<Packet> queue_;
    int64_t queued_frames_ = 0;
    std::vector<Span> cuts_, audible_;
    Stats stats_;
    std::atomic<bool> stop_{false};
    std::atomic<uint64_t> generation_{0};
    unsigned languages_;
    std::thread worker_;
    fs::path binary_, data_;
    Rules rules_;
    std::function<void(const std::string &)> report_;

    void fault(const std::string &message)
    {
        { std::lock_guard<std::mutex> guard(state_lock_);
          if (stats_.fault) return;
          stats_.fault = true; stats_.message = message; }
        if (report_) report_(message);
    }
    void publish(const std::vector<Span> &found, int64_t reviewed, uint64_t generation)
    {
        bool late = false, hit = false;
        {
            std::lock_guard<std::mutex> guard(state_lock_);
            if (generation != generation_.load() || stats_.fault) return;
            for (auto cut : found) {
                if (cut.end < stats_.input_frames - delay_ - rate_ * 10) continue;
                bool existing = std::any_of(cuts_.begin(), cuts_.end(), [&](Span span) { return cut.start >= span.start && cut.end <= span.end; });
                if (!existing) { ++stats_.hits; hit = true; }
                for (auto played : audible_) if (cut.start < played.end && cut.end > played.start) late = true;
                add_span(cuts_, cut);
            }
            stats_.reviewed_frames = std::max(stats_.reviewed_frames, reviewed);
            if (late) { ++stats_.late_hits; stats_.fault = true; stats_.message = "Late detection: output muted. Restart filter and inspect a recording."; }
        }
        if (late && report_) report_("Late detection: output muted");
        else if (hit && report_) report_("Vocabulary match muted");
    }
    void worker()
    {
        std::shared_ptr<Models> models;
        std::vector<VoskRecognizer *> recognizers;
        auto destroy = [&] { if (models) for (auto recognizer : recognizers) models->api->recognizer_free(recognizer); recognizers.clear(); };
        try {
            models = shared_models(binary_, data_);
            if (stop_) return;
            size_t unknown = 0;
            for (const auto &rule : rules_.rules) for (const auto &part : rule) {
                if (!part.prefix) {
                    bool known = false;
                    for (size_t index = 0; index < models->models.size(); ++index)
                        if ((languages_ & (1u << index)) && models->api->model_find_word(models->models[index], utf8(part.text).c_str()) >= 0) known = true;
                    if (!known) ++unknown;
                }
            }
            { std::lock_guard<std::mutex> guard(state_lock_); stats_.ready = true;
              stats_.rule_count = rules_.rules.size(); stats_.unknown_exact_tokens = unknown;
              stats_.message = "Local speech recognition active; rules " + std::to_string(rules_.rules.size()) +
                               "; exact tokens absent from both model vocabularies: " + std::to_string(unknown); }
            int64_t origin = 0, consumed = 0, last_partial = -rate_;
            uint64_t recognizer_generation = UINT64_MAX;
            while (!stop_) {
                { std::lock_guard<std::mutex> guard(state_lock_); if (stats_.fault) break; }
                Packet packet;
                {
                    std::unique_lock<std::mutex> lock(queue_lock_);
                    if (!queue_signal_.wait_for(lock, std::chrono::milliseconds(800), [&] { return stop_ || !queue_.empty(); })) {
                        lock.unlock();
                        if (!recognizers.empty()) {
                            std::vector<Span> final_cuts;
                            for (auto recognizer : recognizers)
                                for (auto cut : rules_.find(json::parse(models->api->final_result(recognizer)), rate_, origin)) add_span(final_cuts, cut);
                            publish(final_cuts, origin + consumed, recognizer_generation);
                            destroy();
                        }
                        continue;
                    }
                    if (stop_) break;
                    packet = std::move(queue_.front()); queue_.pop_front();
                    queued_frames_ -= (int64_t)packet.mono.size();
                }
                if (packet.generation != generation_.load()) continue;
                if (packet.generation != recognizer_generation) destroy();
                if (recognizers.empty()) {
                    origin = packet.start; consumed = 0; last_partial = -rate_;
                    recognizer_generation = packet.generation;
                    for (size_t index = 0; index < models->models.size(); ++index) {
                        if (!(languages_ & (1u << index))) continue;
                        auto model = models->models[index];
                        auto recognizer = models->api->recognizer_new(model, (float)rate_);
                        if (!recognizer) throw std::runtime_error("Cannot create recognizer");
                        recognizers.push_back(recognizer);
                        models->api->set_words(recognizer, 1);
                        models->api->set_partial_words(recognizer, 1);
                    }
                }
                consumed += (int64_t)packet.mono.size();
                bool partial = consumed - last_partial >= rate_ / 5;
                std::vector<Span> found;
                for (auto recognizer : recognizers) {
                    int accepted = models->api->accept(recognizer, reinterpret_cast<const char *>(packet.mono.data()), (int)(packet.mono.size() * 2));
                    if (accepted < 0) throw std::runtime_error("Speech recognition failed");
                    if (accepted || partial) {
                        const char *text = accepted ? models->api->result(recognizer) : models->api->partial(recognizer);
                        for (auto cut : rules_.find(json::parse(text), rate_, origin)) add_span(found, cut);
                    }
                }
                if (partial) last_partial = consumed;
                publish(found, origin + std::max<int64_t>(0, consumed - rate_ * 3 / 2), recognizer_generation);
            }
            destroy();
        } catch (const std::exception &error) { destroy(); fault(error.what()); }
    }
public:
    Engine(int rate, int channels, int delay_seconds, fs::path binary, fs::path data,
           Rules rules, std::function<void(const std::string &)> report = {}, unsigned languages = 3)
        : rate_(rate), channels_(channels), delay_((int64_t)rate * delay_seconds),
          capacity_((int64_t)rate * (delay_seconds + 8)), languages_(languages),
          binary_(std::move(binary)), data_(std::move(data)), rules_(std::move(rules)), report_(std::move(report))
    {
        if (rate < 16000 || rate > 192000 || channels < 1 || channels > 8 || delay_seconds < 3 || delay_seconds > 5 || !(languages & 3))
            throw std::runtime_error("Unsupported audio format or delay");
        ring_.assign(channels_, std::vector<float>((size_t)capacity_, 0));
        worker_ = std::thread([this] { worker(); });
    }
    ~Engine() { stop_ = true; queue_signal_.notify_all(); if (worker_.joinable()) worker_.join(); }
    Stats stats() {
        Stats result;
        { std::lock_guard<std::mutex> guard(state_lock_); result = stats_; }
        { std::lock_guard<std::mutex> guard(queue_lock_); result.queued_frames = queued_frames_; }
        return result;
    }
    std::vector<Span> muted_spans() { std::lock_guard<std::mutex> guard(state_lock_); return cuts_; }
    int sample_rate() const { return rate_; }
    int channels() const { return channels_; }
    double delay_seconds() const { return (double)delay_ / rate_; }
    void panic(bool value) { std::lock_guard<std::mutex> guard(state_lock_); stats_.panic = value; }
    void resync()
    {
        std::scoped_lock lock(state_lock_, queue_lock_);
        ++generation_;
        stats_.input_frames = stats_.reviewed_frames = 0;
        ++stats_.resets;
        cuts_.clear(); audible_.clear(); queue_.clear(); queued_frames_ = 0;
        // The next delay_ samples are silent. All subsequently read ring slots
        // have been overwritten by the new stream; stale packets cannot approve them.
    }
    void process(float *const *planes, uint32_t frames)
    {
        if (!frames) return;
        bool failed;
        { std::lock_guard<std::mutex> guard(state_lock_); failed = stats_.fault; }
        if (failed) {
            for (int channel = 0; channel < channels_; ++channel)
                if (planes[channel]) std::fill_n(planes[channel], frames, 0.0f);
            return;
        }
        if (frames > (uint32_t)rate_ * 2) {
            fault("Oversized audio packet: restart the filter");
            for (int channel = 0; channel < channels_; ++channel)
                if (planes[channel]) std::fill_n(planes[channel], frames, 0.0f);
            return;
        }
        Packet packet;
        packet.mono.resize(frames);
        {
            std::lock_guard<std::mutex> guard(state_lock_);
            packet.start = stats_.input_frames;
            packet.generation = generation_.load();
            int64_t audible_start = -1;
            for (uint32_t i = 0; i < frames; ++i) {
                int64_t input = stats_.input_frames + i, output = input - delay_;
                float mono = 0;
                for (int channel = 0; channel < channels_; ++channel) {
                    float value = planes[channel] ? planes[channel][i] : 0;
                    if (!std::isfinite(value)) value = 0;
                    ring_[channel][(size_t)(input % capacity_)] = value;
                    mono += value / channels_;
                }
                packet.mono[i] = (int16_t)std::lround(std::clamp(mono, -1.0f, 1.0f) * 32767);
                bool approved = output >= 0 && output < stats_.reviewed_frames;
                bool allowed = approved && !stats_.fault && !stats_.panic;
                if (output >= 0 && !approved) ++stats_.unreviewed_frames;
                if (allowed) for (auto cut : cuts_) if (output >= cut.start && output < cut.end) { allowed = false; break; }
                for (int channel = 0; channel < channels_; ++channel)
                    if (planes[channel]) planes[channel][i] = allowed ? ring_[channel][(size_t)(output % capacity_)] : 0;
                if (allowed && audible_start < 0) audible_start = output;
                if (!allowed && audible_start >= 0) { add_span(audible_, {audible_start, output}); audible_start = -1; }
            }
            stats_.input_frames += frames;
            if (audible_start >= 0) add_span(audible_, {audible_start, stats_.input_frames - delay_});
            int64_t cutoff = stats_.input_frames - delay_ - rate_ * 10;
            auto old = [&](Span span) { return span.end < cutoff; };
            cuts_.erase(std::remove_if(cuts_.begin(), cuts_.end(), old), cuts_.end());
            audible_.erase(std::remove_if(audible_.begin(), audible_.end(), old), audible_.end());
        }
        bool overflow = false;
        {
            std::lock_guard<std::mutex> lock(queue_lock_);
            if (queued_frames_ + frames > (int64_t)rate_ * 6) overflow = true;
            else { queued_frames_ += frames; queue_.push_back(std::move(packet)); }
        }
        if (overflow) fault("Recognition queue overflow: this source is muted until restarted");
        else queue_signal_.notify_one();
    }
};
} // namespace sg
