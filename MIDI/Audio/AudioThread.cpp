// idk how but this is blazingly fast

#include "AudioThread.h"
#include "imgui.h"
#include <thread>
#include <vector>
#include <array>
#include <queue>
#include <algorithm>
#include <chrono>
#include <climits>
#include <system_error>
#include "MIDI/TempoMap.h"
#include "MIDI/MIDIDefs.h"
#include "MIDI/EDO31Tuning.h"

#include "Debug/Logger.h"

namespace
{
	// REFACTOR: one caller per translation unit; Debug/Logger.h stays out of pch.h by design.
	static inline Logger::LogCaller logger = Logger::GetCaller("AudioThread");
}

void AudioThread::Start(MIDISequence* seq, std::shared_ptr<MIDITimer> timer)
{
    if (!seq || !timer)
    {
        logger.Warn("AudioThread::Start ignored: sequence or timer is null");
        return;
    }

    Stop();
    // REFACTOR: MIDIOut used to swallow its own init result; the outcome is logged here as well so a
    // missing MIDI backend is visible even when playback still "starts".
    midiOut->Initialize(synthDevice);

    // 31-EDO: tune the three lanes on the synth before any note is sent. The tunings stay
    // on the synth until Stop sends the neutral ones.
    if (seq->edo31Tuned)
    {
        for (int lane = 0; lane < 3; ++lane)
            midiOut->SendSysEx(EDO31Tuning::ScaleMessages[lane], EDO31Tuning::kScaleMessageSize);
    }

    logger.Info("Starting audio thread");
    stopFlag = false;

    std::thread audioThread;
    try
    {
    audioThread = std::thread([this, seq, timer]() {
        auto* tempoMap = seq->GetTempoMap();
        if (!tempoMap)
        {
            threadWorking = false;
            return;
        }

        const auto resolution = seq->resolution;
        const auto& chEvs = seq->mergedEvents;

        // Channel state goes out as the 31-EDO layout needs it when tuning is on (a controller,
        // program change, pressure or bend is copied to the group's three lanes).
        auto sendChannelEvent = [&](uint32_t message)
            {
                if (!seq->edo31Tuned)
                {
                    midiOut->SendEvent(message);
                    return;
                }
                uint32_t mapped[3];
                const int count = EDO31Tuning::MapMessage(message, mapped);
                for (int i = 0; i < count; ++i)
                    midiOut->SendEvent(mapped[i]);
            };

        // The song is walked instead of copied into one big sorted array. A large MIDI has
        // hundreds of millions of notes, and two 16-byte events for each of them used to be
        // tens of gigabytes (and a bad_alloc that killed the process when it did not fit).
        // Every note already lives in a per-key sequence sorted by tick, so the player only
        // keeps a cursor per key, one pending note-off per key, and the channel-event cursor.
        struct NoteHead
        {
            long tick;
            uint32_t key;
        };

        struct NoteHeadLater
        {
            bool operator()(const NoteHead& a, const NoteHead& b) const
            {
                if (a.tick != b.tick) return a.tick > b.tick;
                return a.key > b.key;
            }
        };

        struct PendingOff
        {
            long tick;
            uint32_t message;
        };

        struct PendingOffLater
        {
            bool operator()(const PendingOff& a, const PendingOff& b) const
            {
                return a.tick > b.tick;
            }
        };

        std::priority_queue<NoteHead, std::vector<NoteHead>, NoteHeadLater> noteHeads;
        std::priority_queue<PendingOff, std::vector<PendingOff>, PendingOffLater> pendingOffs;
        std::array<size_t, MIDI_KEYS> noteCursor{};
        size_t chCursor = 0;

        auto currentTick = [&](bool usePauseTime) -> long
            {
                const double seconds =
                    usePauseTime && timer->IsPaused() ? timer->GetPauseTime() : timer->Elapsed();

                return seq->timeBased
                    ? (long)(seconds * TIME_BASED_MULTIPLIER)
                    : (long)tempoMap->SecsToTicksFromMap(resolution, seconds);
            };

        // Point every stream at `tick` and send the controller / program state needed to play
        // from there. Notes that already started are not retriggered, exactly like before.
        auto syncToTick = [&](long tick)
            {
                noteHeads = decltype(noteHeads)();
                pendingOffs = decltype(pendingOffs)();

                for (size_t key = 0; key < MIDI_KEYS; ++key)
                {
                    const NoteSequence& notes = seq->mergedNotes[key];

                    size_t lo = 0, hi = notes.Size();
                    while (lo < hi)
                    {
                        const size_t mid = lo + (hi - lo) / 2;
                        if ((long)notes.tick[mid] < tick) lo = mid + 1;
                        else hi = mid;
                    }

                    noteCursor[key] = lo;
                    if (lo < notes.Size())
                        noteHeads.push({ (long)notes.tick[lo], static_cast<uint32_t>(key) });
                }

                chCursor = 0;
                while (chCursor < chEvs.size() && chEvs[chCursor].tick <= tick)
                    ++chCursor;

                for (size_t i = 0; i < chCursor; ++i)
                    sendChannelEvent(chEvs[i].message);
            };

        syncToTick(currentTick(true));

        bool wasMuted = false;

        while (!stopFlag)
        {
            if (audioMuted)
            {
                // While muted nothing may be sent; on unmute the player jumps to the timer's
                // position instead of pouring every event missed during the mute into MIDI out.
                wasMuted = true;
                std::this_thread::sleep_for(std::chrono::microseconds(500));
                continue;
            }

            if (wasMuted)
            {
                wasMuted = false;
                ResetEvents();
                syncToTick(currentTick(true));
            }

            const bool navigated = timer->HasNavigatedRecently();
            const long currPos = currentTick(false);

            if (navigated)
            {
                ResetEvents();
                syncToTick(seq->timeBased
                    ? (long)(timer->GetPauseTime() * TIME_BASED_MULTIPLIER)
                    : (long)tempoMap->SecsToTicksFromMap(resolution, timer->GetPauseTime()));
            }

            if (navigated || timer->PauseRequestedRecently())
            {
                for (int ch = 0; ch < 16; ch++)
                {
                    midiOut->SendEvent(0xB0 | ch | (123 << 8));
                }

                std::this_thread::sleep_for(std::chrono::milliseconds(1));
                continue;
            }

            if (!timer->IsPaused())
            {
                for (;;)
                {
                    // Next due event over note-offs, channel events and note-ons. Offs win a tie,
                    // then channel state, then note-ons.
                    long nextTick = LONG_MAX;
                    int source = 0; // 1 = note-off, 2 = channel event, 3 = note-on

                    if (!pendingOffs.empty())
                    {
                        nextTick = pendingOffs.top().tick;
                        source = 1;
                    }

                    if (chCursor < chEvs.size())
                    {
                        const long tick = chEvs[chCursor].tick;
                        if (tick < nextTick)
                        {
                            nextTick = tick;
                            source = 2;
                        }
                    }

                    if (!noteHeads.empty())
                    {
                        const long tick = noteHeads.top().tick;
                        if (tick < nextTick)
                        {
                            nextTick = tick;
                            source = 3;
                        }
                    }

                    if (source == 0 || nextTick > currPos)
                        break;

                    if (source == 1)
                    {
                        midiOut->SendEvent(pendingOffs.top().message);
                        pendingOffs.pop();
                    }
                    else if (source == 2)
                    {
                        sendChannelEvent(chEvs[chCursor].message);
                        ++chCursor;
                    }
                    else
                    {
                        const uint32_t key = noteHeads.top().key;
                        noteHeads.pop();

                        const NoteSequence& notes = seq->mergedNotes[key];
                        const size_t i = noteCursor[key]++;
                        const long onTick = (long)notes.tick[i];
                        const long offTick = onTick + (long)notes.gate[i];

                        long nextOnTick = LONG_MAX;
                        if (i + 1 < notes.Size())
                        {
                            nextOnTick = (long)notes.tick[i + 1];
                            noteHeads.push({ nextOnTick, key });
                        }

                        uint8_t noteChannel = notes.GetChannel(i);
                        uint8_t noteKey = notes.GetKey(i);
                        bool playable = true;
                        if (seq->edo31Tuned)
                        {
                            // 31-EDO: the step moves to its lane channel and piano key.
                            uint8_t mappedChannel = 0, mappedKey = 0;
                            EDO31Tuning::Pitch(noteKey, noteChannel, mappedChannel, mappedKey);
                            playable = mappedKey < 128; // past the MIDI keys: not played
                            noteChannel = mappedChannel;
                            noteKey = mappedKey;
                        }

                        if (playable)
                        {
                            const uint32_t message =
                                0x90u | noteChannel |
                                ((uint32_t)noteKey << 8) |
                                ((uint32_t)notes.GetVelocity(i) << 16);

                            midiOut->SendEvent(message);

                            // A retrigger cuts the previous note anyway, so clamping the off to it
                            // keeps at most one pending off per key instead of one per note.
                            pendingOffs.push({
                                std::min(offTick, nextOnTick),
                                0x80u | noteChannel | ((uint32_t)noteKey << 8)
                                });
                        }
                    }

                    if (stopFlag || audioMuted) break;
                }
            }

            std::this_thread::sleep_for(std::chrono::microseconds(500));
        }

        ResetEvents();

        // Put the synth back in equal temperament so the next song is not left tuned.
        if (seq->edo31Tuned)
        {
            uint8_t neutral[3][EDO31Tuning::kScaleMessageSize];
            EDO31Tuning::NeutralMessages(neutral);
            for (int lane = 0; lane < 3; ++lane)
                midiOut->SendSysEx(neutral[lane], EDO31Tuning::kScaleMessageSize);
        }

        threadWorking = false;
    });
    }
    catch (const std::system_error& error)
    {
        // REFACTOR: thread construction failures used to be unobservable.
        logger.Error("Failed to spawn the audio thread: {}", error.what());
        threadWorking = false;
        throw;
    }

    this->audioThread = std::move(audioThread);
    threadWorking = true;
    logger.Info("Audio thread started");
}

void AudioThread::ResetEvents()
{
    // hardcoded way to reset CC
    for (int ch = 0; ch < 16; ch++)
    {
        midiOut->SendEvent(0xB0u | ch);
        midiOut->SendEvent(0xB0u | ch | (1u << 8u));
        midiOut->SendEvent(0xB0u | ch | (2u << 8u));
        midiOut->SendEvent(0xB0u | ch | (4u << 8u));
        midiOut->SendEvent(0xB0u | ch | (5u << 8u));
        midiOut->SendEvent(0xB0u | ch | (7u << 8u) | (100u << 16u)); // volume
        midiOut->SendEvent(0xB0u | ch | (8u << 8u) | (64u << 16u));
        midiOut->SendEvent(0xB0u | ch | (10u << 8u) | (64u << 16u)); // pan
        midiOut->SendEvent(0xB0u | ch | (11u << 8u) | (127u << 16u)); // expression

        // sustain, portamento, sostenuto, soft pedal, etc..
        for (unsigned int cc = 64; cc <= 69; cc++)
        {
            midiOut->SendEvent(0xB0u | ch | (cc << 8u));
        }

        for (unsigned int cc = 70; cc <= 79; cc++)
        {
            midiOut->SendEvent(0xB0u | ch | (cc << 8u) | (64u << 16u)); // sound controllers
        }

        midiOut->SendEvent(0xB0u | ch | (91u << 8u) | (40u << 16u)); // reverb

        for (unsigned int cc = 92; cc <= 95; cc++)
        {
            midiOut->SendEvent(0xB0u | ch | (cc << 8u));
        }

        midiOut->SendEvent(0xB0u | ch | (101u << 8u) | (127u << 16u));
        midiOut->SendEvent(0xB0u | ch | (100u << 8u) | (127u << 16u));
        midiOut->SendEvent(0xB0u | ch | (99u << 8u) | (127u << 16u));
        midiOut->SendEvent(0xB0u | ch | (98u << 8u) | (127u << 16u));

        // just in case, send the "reset all controllers" event too
        midiOut->SendEvent(0xB0 | ch | (121 << 8));
        midiOut->SendEvent(0xB0 | ch | (123 << 8));
    }
}

void AudioThread::SelectSynth(const std::string& deviceName)
{
    if (synthDevice == deviceName) return;

    const bool wasPlaying = IsPlaying();

    // Stop first: no thread may send while the old device is closed.
    if (wasPlaying) Stop();

    synthDevice = deviceName;
    midiOut->Shutdown();

    // Start() opens the device again, so a change is heard without pressing play.
    if (wasPlaying) Start(seq, timer);
}

YAML::Node AudioThread::GetSettings()
{
    YAML::Node node;
    node["synthDevice"] = synthDevice;
    return node;
}

void AudioThread::LoadSettings(const YAML::Node& node)
{
    if (!node) return;
    if (node["synthDevice"])
        synthDevice = node["synthDevice"].as<std::string>();
}

void AudioThread::RenderSettings()
{
    // Finding OmniMIDI loads its DLL, so the list is kept until Refresh asks for it again.
    if (!synthDevicesLoaded)
    {
        synthDevices = MIDIOut::GetDevices();
        synthDevicesLoaded = true;
    }

    std::string automatic = "Automatic";
    if (!synthDevices.empty())
        automatic += " (" + synthDevices.front().name + ")";

    const std::string current = synthDevice.empty() ? automatic : synthDevice;

    ImGui::TextUnformatted("Synthesizer");
    ImGui::SameLine(150.0f);
    ImGui::SetNextItemWidth(320.0f);
    if (ImGui::BeginCombo("##synthDevice", current.c_str()))
    {
        if (ImGui::Selectable(automatic.c_str(), synthDevice.empty()))
            SelectSynth(std::string());

        for (const SynthDevice& device : synthDevices)
        {
            if (ImGui::Selectable(device.name.c_str(), synthDevice == device.name))
                SelectSynth(device.name);
        }

        ImGui::EndCombo();
    }

    ImGui::SameLine();
    if (ImGui::Button("Refresh##synthDevices"))
        synthDevices = MIDIOut::GetDevices();

    ImGui::TextDisabled("Comet sends every note to this synthesizer. OmniMIDI needs its driver; "
        "Microsoft GS Wavetable Synth and VirtualMIDISynth are Windows MIDI ports.");

    const std::string opened = midiOut->GetDeviceName();
    if (!opened.empty())
        ImGui::TextDisabled("Now using: %s", opened.c_str());

    const std::string& lastError = midiOut->GetOpenError();
    if (!lastError.empty())
        ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.35f, 1.0f), "%s", lastError.c_str());

    if (synthDevices.empty())
        ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.35f, 1.0f),
            "No synthesizer was found. Install OmniMIDI or a Windows MIDI synthesizer, then press Refresh.");
}
