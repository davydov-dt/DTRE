// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// openrts-sound-check <installation root>
//
// Parses every .sms and .ws file of an installation, resolves the sound files
// the scripts use and (with the audio module) decodes them. Prints a summary,
// unknown keywords and the first failures. Exit code 1 on parse failures.
//
// openrts-sound-check --levels <installation root> <script> [--heard <share>] [--volume <master>]
//                     [--channels <n>] [--seconds <s>] [--trace] [code ...]
//
// How loud a script's sounds come out of the mixer (a sound said to be
// quiet: the numbers, without listening). Each discrete trigger of the
// script's group for the player's train that starts a sound (or only the
// codes given) is played alone, in the cab, heard at the listener, through
// the engine without a device: nothing reaches the speakers. A line a
// sound: the volume the script gives it (the group's times the stream's
// times <share>: what passes into the listener's room, 1 by default), what
// the mixer makes of it (v^1.5, in full from 1 up, times <master>: 1 by
// default, as RTS, which has no master volume; the game's default is 0.5),
// and the output's peak and RMS in dB of full scale: a one-shot's to its
// end, a loop's over the last second of <s> (8 by default). With more than
// two channels (a 5.1 or 7.1 device) the RMS of each. The group's own
// initial sounds, if it has any, play along. --trace: the script runner's
// trace on stderr (what each stream starts, and at which volume).
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include <openrts/audio/audio_engine.hpp>
#include <openrts/audio/sound_bank.hpp>
#include <openrts/audio/sound_instance.hpp>
#include <openrts/core/core.hpp>
#include <openrts/core/installation.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/formats/sound.hpp>

namespace {

using namespace openrts;

void walk(const core::Vfs& vfs, const core::VirtualPath& directory,
          const std::function<void(const core::VirtualPath&)>& visit) {
    for (const auto& entry : vfs.list(directory)) {
        if (entry.directory) {
            walk(vfs, entry.path, visit);
        } else {
            visit(entry.path);
        }
    }
}

// dB of full scale, or of a factor; -120 for nothing.
double decibels(const double amplitude) {
    return amplitude > 1e-6 ? 20.0 * std::log10(amplitude) : -120.0;
}

const char* const levels_usage = "openrts-sound-check --levels <installation root> <script> [--heard <share>] [--volume <master>] "
                                 "[--channels <n>] [--seconds <s>] [--trace] [code ...]";

// --levels: each sound of a script played alone through the engine without
// a device, and how loud it comes out.
int levels(const int argc, char** argv) {
    std::vector<std::string> names;
    std::vector<std::uint32_t> codes;
    float heard = 1.0f, master = 1.0f, seconds = 8.0f;
    std::uint32_t channels = 2;
    bool trace = false;
    for (int i = 2; i < argc; ++i) {
        const std::string arg = argv[i];
        const bool more = i + 1 < argc;
        if (arg == "--trace") trace = true;
        else if (arg == "--heard" && more) heard = std::strtof(argv[++i], nullptr);
        else if (arg == "--volume" && more) master = std::strtof(argv[++i], nullptr);
        else if (arg == "--seconds" && more) seconds = std::strtof(argv[++i], nullptr);
        else if (arg == "--channels" && more) channels = static_cast<std::uint32_t>(std::strtoul(argv[++i], nullptr, 10));
        else if (names.size() < 2) names.push_back(arg);
        else codes.push_back(static_cast<std::uint32_t>(std::strtoul(argv[i], nullptr, 10)));
    }
    if (names.size() < 2 || channels == 0 || channels > 8 || seconds < 0.02f) {
        std::fprintf(stderr, "usage: %s\n", levels_usage);
        return 2;
    }
    const std::filesystem::path root = core::utf8_path(names[0]);
    core::Vfs vfs;
    core::mount_installation(vfs, root, core::load_installation_config(root));
    const auto path = core::VirtualPath::parse(names[1]);
    if (!path) {
        std::fprintf(stderr, "%s: not a path in the installation\n", names[1].c_str());
        return 2;
    }
    const auto script = std::make_shared<formats::SoundScript>(formats::load_sound_script(vfs, *path));
    const auto owner = formats::SoundOwner::player_train;
    const auto* group = script->ok() ? script->select_group(owner) : nullptr;
    if (!group) {
        std::fprintf(stderr, "%s: %s\n", names[1].c_str(), script->ok() ? "no group for the player's train" : script->error.c_str());
        return 2;
    }
    struct Sound {
        std::uint32_t code{};
        float volume{}; // the stream's
        std::string file;
        bool loop = false;
    };
    std::vector<Sound> sounds;
    for (const auto& stream : group->streams) {
        for (const auto& trigger : stream.triggers) {
            if (trigger.kind != formats::SoundTriggerKind::discrete) continue;
            if (!codes.empty() && std::find(codes.begin(), codes.end(), trigger.code) == codes.end()) continue;
            for (const auto& action : trigger.actions) {
                const bool loop =
                    action.kind == formats::SoundActionKind::start_loop || action.kind == formats::SoundActionKind::start_loop_release;
                if ((!loop && action.kind != formats::SoundActionKind::play_one_shot) || action.files.empty()) continue;
                sounds.push_back({trigger.code, stream.volume, action.files.front().name, loop});
                break;
            }
        }
    }
    std::map<std::string, std::shared_ptr<const audio::AudioClip>> clips;
    const auto lookup = [&](const std::string& name) -> std::shared_ptr<const audio::AudioClip> {
        if (const auto it = clips.find(name); it != clips.end()) return it->second;
        const auto file = audio::find_sound_file(vfs, *path, name);
        return clips[name] = file ? audio::load_clip(vfs, *file) : nullptr;
    };
    constexpr std::uint32_t rate = 48000;
    constexpr std::uint32_t step = rate / 50; // 20 ms an update
    const auto steps = static_cast<std::size_t>(seconds * 50.0f);
    std::vector<float> mix(static_cast<std::size_t>(step) * channels);
    std::printf("%s: group %d, volume %.2f; heard %.2f, master %.2f, %u channels\n", names[1].c_str(), group->level, group->volume,
                heard, master, channels);
    std::printf("%6s  %-28s %7s %7s %8s %8s\n", "code", "file", "volume", "mixer", "peak", "rms");
    for (const auto& sound : sounds) {
        audio::AudioEngine engine({.device = false, .channels = channels, .sample_rate = rate});
        if (!engine.ok()) {
            std::fprintf(stderr, "the engine without a device did not start\n");
            return 2;
        }
        engine.set_volume(master);
        audio::SoundInstance instance(script, *group, owner, lookup, 1);
        if (trace) instance.set_trace("code " + std::to_string(sound.code));
        audio::SoundInputs inputs;
        inputs.camera = audio::SoundCamera::cab;
        inputs.at_listener = true;
        inputs.gain = heard;
        instance.update(0.02f, inputs, engine); // the group comes on
        const std::array<std::uint32_t, 1> code{sound.code};
        inputs.discrete = code;
        instance.update(0.02f, inputs, engine);
        inputs.discrete = {};
        // Every 20 ms: each channel's sum of squares; the peak of all.
        std::vector<std::vector<double>> squares;
        float peak = 0.0f;
        for (std::size_t k = 0; k < steps; ++k) {
            engine.render(mix.data(), step);
            auto& sums = squares.emplace_back(channels, 0.0);
            for (std::size_t i = 0; i < mix.size(); ++i) {
                sums[i % channels] += static_cast<double>(mix[i]) * mix[i];
                peak = (std::max)(peak, std::abs(mix[i]));
            }
            instance.update(0.02f, inputs, engine);
            engine.update();
            if (!sound.loop && engine.active_voices() == 0) break;
        }
        // A one-shot: all of it; a loop: its last second.
        const std::size_t from = sound.loop && squares.size() > 50 ? squares.size() - 50 : 0;
        std::vector<double> rms(channels, 0.0);
        for (std::size_t k = from; k < squares.size(); ++k)
            for (std::uint32_t c = 0; c < channels; ++c) rms[c] += squares[k][c];
        for (auto& r : rms) r = std::sqrt(r / (static_cast<double>(squares.size() - from) * step));
        const double volume = static_cast<double>(group->volume) * sound.volume * heard;
        const double mixer = (volume >= 1.0 ? 1.0 : volume > 0.0 ? std::pow(volume, 1.5) : 0.0) * master;
        std::printf("%6u  %-28s %7.3f %7.1f %8.1f %8.1f", sound.code, sound.file.c_str(), volume, decibels(mixer), decibels(peak),
                    decibels(*std::max_element(rms.begin(), rms.end())));
        if (channels > 2) {
            std::printf("  channels:");
            for (const double r : rms) std::printf(" %.1f", decibels(r));
        }
        std::printf("%s\n", clips[sound.file] ? "" : "  (no such file)");
    }
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    core::Utf8CommandLine command_line(argc, argv);
    core::utf8_console();
    if (argc >= 2 && std::string_view(argv[1]) == "--levels") return levels(argc, argv);
    if (argc < 2) {
        std::fprintf(stderr, "usage: openrts-sound-check <installation root>\n       %s\n", levels_usage);
        return 2;
    }
    const std::filesystem::path root = core::utf8_path(argv[1]);
    core::Vfs vfs;
    core::mount_installation(vfs, root, core::load_installation_config(root));

    std::vector<core::VirtualPath> scripts;
    std::vector<core::VirtualPath> world_files;
    for (const char* top : {"SOUND", "TRAINS", "ROUTES"}) {
        const auto directory = core::VirtualPath::parse(top);
        if (!directory) continue;
        walk(vfs, *directory, [&](const core::VirtualPath& path) {
            const auto extension = core::fold_case(path.extension());
            if (extension == ".sms") scripts.push_back(path);
            if (extension == ".ws") world_files.push_back(path);
        });
    }

    std::size_t failed = 0;
    std::size_t streams = 0;
    std::size_t triggers = 0;
    std::size_t no_camera = 0;      // groups whose Activation lists no camera
    std::size_t no_activation = 0;  // ... of them without an Activation block
    std::vector<std::string> no_camera_examples;
    std::size_t inert_triggers = 0; // trigger blocks RTS does not recognise
    std::size_t inert_actions = 0;  // actions without a keyword RTS recognises
    std::map<std::string, std::size_t> unknown;
    std::map<std::string, std::vector<std::string>> missing; // sound file -> scripts
    std::set<std::string> resolved;
    std::vector<std::string> failures;
    for (const auto& path : scripts) {
        const auto script = formats::load_sound_script(vfs, path);
        if (!script.ok()) {
            ++failed;
            if (failures.size() < 15) failures.push_back(path.str() + ": " + script.error);
            continue;
        }
        for (const auto& name : script.unknown) ++unknown[name];
        for (const auto& group : script.groups) {
            const auto& activation = group.activation;
            if (!activation.cab_camera && !activation.external_camera && !activation.passenger_camera) {
                ++no_camera;
                if (!activation.present) ++no_activation;
                if (no_camera_examples.size() < 5) no_camera_examples.push_back(path.str());
            }
            streams += group.streams.size();
            for (const auto& stream : group.streams) {
                triggers += stream.triggers.size();
                for (const auto& trigger : stream.triggers) {
                    if (trigger.kind == formats::SoundTriggerKind::unknown) ++inert_triggers;
                    for (const auto& action : trigger.actions) inert_actions += action.kind == formats::SoundActionKind::none;
                    for (const auto& action : trigger.actions) {
                        for (const auto& file : action.files) {
                            if (const auto found = audio::find_sound_file(vfs, path, file.name)) {
                                resolved.insert(found->str());
                            } else {
                                missing[file.name].push_back(path.str());
                            }
                        }
                    }
                }
            }
        }
    }

    std::size_t sources = 0;
    std::size_t world_failed = 0;
    for (const auto& path : world_files) {
        const auto tile = formats::load_world_sounds(vfs, path);
        if (!tile.ok()) {
            ++world_failed;
            if (failures.size() < 15) failures.push_back(path.str() + ": " + tile.error);
        }
        sources += tile.sources.size();
    }

    // Decode every sound file the scripts reach.
    std::size_t decoded = 0;
    std::size_t looped = 0;
    std::vector<std::string> decode_failures;
    for (const auto& key : resolved) {
        const auto path = core::VirtualPath::parse(key); // key holds the path text
        std::string error;
        const auto clip = path ? audio::load_clip(vfs, *path, &error) : nullptr;
        if (!clip) {
            if (decode_failures.size() < 15) decode_failures.push_back(key + ": " + error);
            continue;
        }
        ++decoded;
        looped += clip->loop_end > clip->loop_start ? 1 : 0;
    }

    std::printf("scripts: %zu parsed, %zu failed; %zu streams, %zu triggers\n", scripts.size() - failed, failed, streams,
                triggers);
    std::printf("as RTS reads them: %zu triggers and %zu actions do nothing; %zu groups list no activation camera\n",
                inert_triggers, inert_actions, no_camera);
    std::printf("  of those, %zu have no Activation block\n", no_activation);
    for (const auto& example : no_camera_examples) std::printf("  e.g. %s\n", example.c_str());
    std::printf("world sound files: %zu, %zu failed, %zu sources\n", world_files.size(), world_failed, sources);
    std::printf("sound files: %zu used, %zu decoded (%zu with a loop region), %zu names missing\n", resolved.size(),
                decoded, looped, missing.size());
    if (!unknown.empty()) {
        std::printf("unknown keywords:\n");
        for (const auto& [name, count] : unknown) std::printf("  %-32s %zu scripts\n", name.c_str(), count);
    }
    std::size_t shown = 0;
    for (const auto& [name, users] : missing) {
        if (shown++ >= 10) break;
        std::printf("  missing %s (%zu scripts, e.g. %s)\n", name.c_str(), users.size(), users.front().c_str());
    }
    for (const auto& line : failures) std::printf("  FAIL %s\n", line.c_str());
    for (const auto& line : decode_failures) std::printf("  DECODE %s\n", line.c_str());
    return failed > 0 || world_failed > 0 || decoded != resolved.size() ? 1 : 0;
}
