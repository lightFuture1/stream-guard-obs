#include "engine.hpp"
#include "disposer.hpp"
#include "version.hpp"
#include <iostream>

namespace {
void require(bool condition, const char *message) { if (!condition) throw std::runtime_error(message); }

std::vector<float> read_wav(const sg::fs::path &path)
{
    std::ifstream input(path, std::ios::binary);
    require((bool)input, "Missing synthetic speech fixture");
    char magic[12]; input.read(magic, 12);
    require(!memcmp(magic, "RIFF", 4) && !memcmp(magic + 8, "WAVE", 4), "Not a WAV");
    uint16_t channels = 0, format = 0, bits = 0;
    uint32_t rate = 0;
    std::vector<int16_t> pcm;
    while (input) {
        char id[4]; uint32_t size = 0;
        input.read(id, 4); input.read(reinterpret_cast<char *>(&size), 4);
        if (!input) break;
        if (!memcmp(id, "fmt ", 4)) {
            std::vector<char> data(size); input.read(data.data(), size);
            require(size >= 16, "Invalid WAV format");
            memcpy(&format, data.data(), 2); memcpy(&channels, data.data() + 2, 2);
            memcpy(&rate, data.data() + 4, 4); memcpy(&bits, data.data() + 14, 2);
        } else if (!memcmp(id, "data", 4)) {
            pcm.resize(size / 2); input.read(reinterpret_cast<char *>(pcm.data()), size);
        } else input.seekg(size, std::ios::cur);
        if (size & 1) input.seekg(1, std::ios::cur);
    }
    require(format == 1 && channels == 1 && bits == 16 && rate > 0 && !pcm.empty(), "Need mono PCM16 fixture");
    size_t count = (size_t)std::ceil((double)pcm.size() * 48000 / rate);
    std::vector<float> result(count);
    for (size_t i = 0; i < count; ++i) {
        double position = (double)i * rate / 48000;
        size_t a = std::min((size_t)position, pcm.size() - 1), b = std::min(a + 1, pcm.size() - 1);
        result[i] = (float)((pcm[a] * (1 - (position - a)) + pcm[b] * (position - a)) / 32768);
    }
    return result;
}

void write_wav(const sg::fs::path &path, const std::vector<float> &samples)
{
    std::ofstream out(path, std::ios::binary);
    uint32_t data = (uint32_t)samples.size() * 2, size = 36 + data, rate = 48000, bytes = rate * 2;
    uint16_t pcm = 1, channels = 1, align = 2, bits = 16;
    uint32_t fmt_size = 16;
    out.write("RIFF", 4); out.write((char *)&size, 4); out.write("WAVEfmt ", 8); out.write((char *)&fmt_size, 4);
    out.write((char *)&pcm, 2); out.write((char *)&channels, 2); out.write((char *)&rate, 4); out.write((char *)&bytes, 4);
    out.write((char *)&align, 2); out.write((char *)&bits, 2); out.write("data", 4); out.write((char *)&data, 4);
    for (float sample : samples) { int16_t value = (int16_t)std::lround(std::clamp(sample, -1.0f, 1.0f) * 32767); out.write((char *)&value, 2); }
}

void lexical_tests()
{
    sg::Rules rules;
    rules.add("Ёлка\nбанан*\nhello world\n# comment\n");
    auto match = [&](const char *word) {
        return rules.find(sg::json{{"result", sg::json::array({{{"word", word}, {"start", .3}, {"end", .7}}})}}, 48000);
    };
    require(!match("ЕЛКА").empty(), "Cyrillic and yo normalization failed");
    require(!match("бананами").empty(), "Explicit suffix matching failed");
    require(match("hello").empty(), "Phrase matched a single word");
    sg::Rules exact; exact.add("бан");
    require(exact.find(sg::json{{"result", sg::json::array({{{"word", "банан"}, {"start", .3}, {"end", .7}}})}}, 48000).empty(), "Substring false positive");
    auto phrase = rules.find(sg::json{{"result", sg::json::array({{{"word", "hello"}, {"start", 1.0}, {"end", 1.2}},
                              {{"word", "world"}, {"start", 1.3}, {"end", 1.7}}})}}, 48000);
    require(phrase.size() == 1 && phrase[0].start == 36000 && phrase[0].end == 98400, "Phrase timing/padding failed");
    rules.add("банан", true);
    require(match("банан").empty(), "Exact exception did not override matching rule");
    require(!match("бананами").empty(), "Exact exception incorrectly disabled a different inflection");
    rules.add("hello world", true);
    require(rules.find(sg::json{{"result", sg::json::array({{{"word", "hello"}, {"start", 1.0}, {"end", 1.2}},
                              {{"word", "world"}, {"start", 1.3}, {"end", 1.7}}})}}, 48000).empty(), "Phrase exception failed");
}
} // namespace

int wmain(int argc, wchar_t **argv)
{
    try {
        require(argc == 2, "Pass the native project directory");
        sg::fs::path root = argv[1], stage = root / (std::string("stage-") + SG_VERSION) / "stream-guard", project = root.parent_path();
        sg::fs::create_directories(root / "test-output");
        lexical_tests();
        std::vector<std::vector<float>> inputs{read_wav(project / "tests/fixtures/russian.wav"), read_wav(project / "tests/fixtures/english.wav")};
        std::vector<std::unique_ptr<sg::Engine>> engines;
        for (int i = 0; i < 2; ++i) {
            sg::Rules rules;
            rules.file(project / "presets/risk-ru.txt"); rules.file(project / "presets/risk-en.txt"); rules.file(project / "presets/demo.txt");
            engines.push_back(std::make_unique<sg::Engine>(48000, 2, 5, stage, stage / "data", std::move(rules)));
        }
        for (auto &engine : engines) {
            for (int retry = 0; retry < 100 && !engine->stats().ready && !engine->stats().fault; ++retry) std::this_thread::sleep_for(std::chrono::milliseconds(100));
            require(engine->stats().ready && !engine->stats().fault, engine->stats().message.c_str());
        }
        size_t frames = std::max(inputs[0].size(), inputs[1].size()) + 6 * 48000;
        size_t blocks = (frames + 4799) / 4800;
        std::vector<std::vector<float>> outputs(2);
        std::vector<std::vector<sg::Span>> observed_cuts(2);
        auto start = sg::Clock::now();
        for (size_t block = 0; block < blocks; ++block) {
            std::this_thread::sleep_until(start + std::chrono::milliseconds(block * 100));
            for (size_t source = 0; source < engines.size(); ++source) {
                std::vector<float> left(4800), right(4800);
                for (size_t i = 0; i < 4800; ++i) { size_t frame = block * 4800 + i; if (frame < inputs[source].size()) left[i] = right[i] = inputs[source][frame]; }
                float *planes[2]{left.data(), right.data()};
                engines[source]->process(planes, 4800);
                require(left == right, "Stereo planes diverged");
                outputs[source].insert(outputs[source].end(), left.begin(), left.end());
                for (auto cut : engines[source]->muted_spans()) sg::add_span(observed_cuts[source], cut);
            }
        }
        sg::json results = sg::json::array();
        for (size_t source = 0; source < engines.size(); ++source) {
            auto stats = engines[source]->stats();
            require(!stats.fault && stats.late_hits == 0 && stats.hits > 0, "Speech moderation failed or detected too late");
            require(stats.unreviewed_frames == 0, "Native recognizer could not keep up with two sources");
            require(std::all_of(outputs[source].begin(), outputs[source].begin() + 5 * 48000, [](float x) { return x == 0; }), "Startup leaked undelayed audio");
            require(std::any_of(outputs[source].begin(), outputs[source].end(), [](float x) { return x != 0; }), "All ordinary speech was muted");
            sg::json intervals = sg::json::array();
            for (auto cut : observed_cuts[source]) {
                int64_t lo = cut.start + 5 * 48000, hi = std::min<int64_t>(cut.end + 5 * 48000, outputs[source].size());
                require(std::all_of(outputs[source].begin() + lo, outputs[source].begin() + hi, [](float x) { return x == 0; }), "Target word leaked from delayed buffer");
                intervals.push_back({(double)cut.start / 48000, (double)cut.end / 48000});
            }
            std::vector<float> left(4800, .5f), right(4800, .5f); float *planes[2]{left.data(), right.data()};
            engines[source]->panic(true); engines[source]->process(planes, 4800);
            require(std::all_of(left.begin(), left.end(), [](float x) { return x == 0; }), "Emergency mute failed");
            engines[source]->resync();
            require(engines[source]->stats().input_frames == 0 && engines[source]->stats().reviewed_frames == 0,
                    "Resync kept stale approval or audio-clock progress");
            require(engines[source]->stats().panic, "Resync cleared a manual emergency mute");
            require(engines[source]->stats().resets == 1, "Resync was not counted");
            write_wav(root / "test-output" / (source ? "native-english-delayed.wav" : "native-russian-delayed.wav"), outputs[source]);
            results.push_back({{"source", source ? "english" : "russian"}, {"detections", stats.hits}, {"late_detections", stats.late_hits},
                               {"unreviewed_muted_seconds", (double)stats.unreviewed_frames / 48000}, {"muted_intervals_seconds", intervals}});
        }
        sg::Rules empty; empty.add("banana");
        sg::Engine broken(48000, 2, 5, root / "missing-binaries", stage / "data", std::move(empty));
        for (int retry = 0; retry < 30 && !broken.stats().fault; ++retry) std::this_thread::sleep_for(std::chrono::milliseconds(30));
        require(broken.stats().fault, "Missing model library did not latch mute");
        std::vector<float> left(4800, .5f), right(4800, .5f); float *planes[2]{left.data(), right.data()};
        broken.process(planes, 4800);
        require(std::all_of(left.begin(), left.end(), [](float x) { return x == 0; }), "Faulted filter leaked raw audio");
        bool rejected = false;
        try { sg::Rules rules; sg::Engine invalid(48000, 2, 5, stage, stage / "data", std::move(rules), {}, 0); }
        catch (const std::runtime_error &) { rejected = true; }
        require(rejected, "Disabling both recognition languages did not fail closed");
        sg::json report{{"native_lexical_checks", "passed"}, {"sources", results}, {"delay_seconds", 5},
                        {"emergency_and_missing_library_checks", "passed"}};
        std::ofstream(root / "test-output/native-engine.json") << report.dump(2);
        std::cout << report.dump(2) << std::endl;
        return 0;
    } catch (const std::exception &error) { std::cerr << error.what() << std::endl; return 1; }
}
