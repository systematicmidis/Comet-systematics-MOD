#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

// One synthesizer choice for realtime playback. winmmId is the Windows MIDI output
// port number, or -1 for the OmniMIDI (KDMAPI) driver.
struct SynthDevice
{
	std::string name;
	int winmmId = -1;
};

#ifdef _WIN32

#include <windows.h>
#include <mmsystem.h>

typedef void (*KDMAPI_Init)();
typedef void (*KDMAPI_Send)(uint32_t msg);

class MIDIOut
{
public:
	MIDIOut() = default;
	~MIDIOut();

	// An empty name picks OmniMIDI when it is installed, else the first Windows synth.
	void Initialize(const std::string& deviceName = "");
	void Shutdown();
	void SendEvent(uint32_t msg);
	// Sends one complete SysEx message (F0 ... F7) as a long MIDI message. Returns false
	// when the backend cannot send long messages; the message is then dropped.
	bool SendSysEx(const uint8_t* data, size_t len);

	// OmniMIDI when its driver is installed, then every Windows MIDI output port
	// except the Maestro virtual ports (Comet plays Maestro in its own engine).
	static std::vector<SynthDevice> GetDevices();

	const std::string& GetDeviceName() const { return deviceName; }

	// Why the last Initialize() opened nothing, or empty when it worked. Not named
	// GetLastError: that would hide the Windows function of the same name.
	const std::string& GetOpenError() const { return lastError; }
	bool IsReady() const { return initialized || winmm != nullptr; }
private:
	bool OpenOmniMidi();
	bool OpenWinMM(int port, const std::string& name);

	HMODULE omni = nullptr;
	HMIDIOUT winmm = nullptr;

	KDMAPI_Init InitStream = nullptr;
	KDMAPI_Send Send = nullptr;

	// KDMAPI long messages (SysEx), the same MIDIHDR calls as midiOutLongMsg.
	using LongMsgFn = UINT (WINAPI *)(MIDIHDR*, UINT);
	LongMsgFn SendLongData = nullptr;
	LongMsgFn PrepareLongData = nullptr;
	LongMsgFn UnprepareLongData = nullptr;

	std::string deviceName;
	std::string lastError;
	bool winmmSendFailed = false;
	bool initialized = false;
	bool attempted = false;
};

#else

class MIDIOut
{
public:
	MIDIOut() = default;
	~MIDIOut();

	// Only OmniMIDI exists off Windows, so there is nothing to choose from.
	void Initialize(const std::string& deviceName = "");
	void Shutdown();
	void SendEvent(uint32_t msg);
	bool SendSysEx(const uint8_t* data, size_t len);

	static std::vector<SynthDevice> GetDevices() { return {}; }

	const std::string& GetDeviceName() const { return deviceName; }
	const std::string& GetOpenError() const { return lastError; }
	bool IsReady() const { return sendDirectData != nullptr; }
private:
	void* handle = nullptr;
	std::string deviceName;
	std::string lastError;
	bool attempted = false;
	void (*sendDirectData)(uint32_t msg) = nullptr;
	void (*terminateStream)() = nullptr;
};
#endif
