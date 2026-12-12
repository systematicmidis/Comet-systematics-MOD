#pragma once

#include "MIDI/MIDISequence.h"
#include "MIDI/Timer/MIDITimer.h"
#include "MIDIOut.h"
#include "MIDIAudio.h"
#include <memory>
#include <atomic>
#include <mutex>
#include <thread>

class AudioThread : public AudioEngine
{
public:
	AudioThread(std::shared_ptr<MIDIOut> midiOut) : midiOut(midiOut) { }
	~AudioThread()
	{
		Stop();
	}

	std::string GetName() override
	{
		return "Realtime Audio";
	}

	// Its own key: every engine without one would share "audio" and overwrite the others.
	std::string GetSerializationKey() override
	{
		return "realtimeAudio";
	}

	YAML::Node GetSettings() override;
	void LoadSettings(const YAML::Node& node) override;
	void RenderSettings() override;

	bool IsSupported() override
	{
		return true;
	}

	void Initialize() override
	{

	}

	void Destroy() override
	{
		Stop();
		midiOut->Shutdown();
	}

	void Start(MIDISequence* seq, std::shared_ptr<MIDITimer> timer) override;
	void Stop() override
	{
		stopFlag = true;
		if (audioThread.joinable())
		{
			audioThread.join();
		}
		threadWorking = false;
	}
	void Reset() override
	{
		if (!threadWorking) return;
		Stop();
	}

	void Mute() override
	{
		audioMuted = true;
	}

	void Unmute() override
	{
		audioMuted = false;
	}

	bool IsPlaying() override
	{
		return threadWorking;
	}
private:
	std::shared_ptr<MIDIOut> midiOut;
	std::atomic_bool stopFlag = false;
	bool threadWorking = false;
	std::atomic_bool audioMuted = false;
	std::thread audioThread;

	// The synthesizer the notes go to. Empty means the automatic choice.
	std::string synthDevice;
	std::vector<SynthDevice> synthDevices;
	bool synthDevicesLoaded = false;

	void ResetEvents();
	void SelectSynth(const std::string& deviceName);
};