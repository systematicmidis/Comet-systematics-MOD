#include "MIDIOut.h"
#include <iostream>
#include "Utils.h"

#include "Debug/Logger.h"

namespace
{
	// REFACTOR: one caller per translation unit; Debug/Logger.h stays out of pch.h by design.
	static inline Logger::LogCaller logger = Logger::GetCaller("MIDIOut");
}

#ifdef _WIN32

#include <mmsystem.h>

// OmniMIDI lives in another process-facing DLL, and its stream calls can fault on broken
// installs (it has taken Comet down both while sending notes and while terminating at exit).
// Everything the driver exposes is called behind a fault guard so a driver fault stays a
// dropped MIDI message instead of an access violation in the middle of Comet.
namespace
{
	bool GuardInitialize(KDMAPI_Init fn)
	{
		__try
		{
			fn();
			return true;
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
			return false;
		}
	}

	bool GuardSend(KDMAPI_Send fn, uint32_t msg)
	{
		__try
		{
			fn(msg);
			return true;
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
			return false;
		}
	}

	bool GuardFreeLibrary(HMODULE module)
	{
		__try
		{
			FreeLibrary(module);
			return true;
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
			return false;
		}
	}

	bool HasOmniMidi()
	{
		HMODULE module = LoadLibraryA("OmniMIDI.dll");
		if (!module) return false;

		FreeLibrary(module);
		return true;
	}

	std::string Utf8FromWide(const wchar_t* text)
	{
		if (!text || !*text) return {};

		const int size = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
		if (size <= 1) return {};

		std::string result(static_cast<size_t>(size), '\0');
		WideCharToMultiByte(CP_UTF8, 0, text, -1, result.data(), size, nullptr, nullptr);
		result.resize(static_cast<size_t>(size - 1));
		return result;
	}
}

std::vector<SynthDevice> MIDIOut::GetDevices()
{
	std::vector<SynthDevice> devices;

	// KDMAPI skips the Windows mixer, so it is offered first and is the automatic choice.
	if (HasOmniMidi())
		devices.push_back({ "OmniMIDI (KDMAPI)", -1 });

	// The ports the system offers: Microsoft GS Wavetable Synth, VirtualMIDISynth,
	// and anything else the user installed.
	const UINT count = midiOutGetNumDevs();
	for (UINT i = 0; i < count; ++i)
	{
		MIDIOUTCAPSW caps{};
		if (midiOutGetDevCapsW(i, &caps, sizeof(caps)) != MMSYSERR_NOERROR)
			continue;

		const std::string name = Utf8FromWide(caps.szPname);

		// Comet has its own Maestro engine, so its virtual ports are not choices
		// here. Picking one would send notes back into Comet, not to a synthesizer.
		if (name.rfind("Maestro", 0) == 0)
		{
			logger.Debug("Skipping port \"{}\": Comet plays Maestro in its own engine", name);
			continue;
		}

		devices.push_back({ name, static_cast<int>(i) });
	}

	for (const SynthDevice& device : devices)
		logger.Debug("Synthesizer available: \"{}\" (port {})", device.name, device.winmmId);

	return devices;
}

void MIDIOut::Initialize(const std::string& requested)
{
	if (attempted) return;
	attempted = true;
	lastError.clear();

	const std::vector<SynthDevice> available = GetDevices();

	const SynthDevice* chosen = nullptr;
	if (!requested.empty())
	{
		for (const SynthDevice& device : available)
		{
			if (device.name == requested)
			{
				chosen = &device;
				break;
			}
		}

		if (!chosen)
			logger.Warn("The saved synthesizer \"{}\" is not installed; using the automatic choice", requested);
	}

	if (!chosen && !available.empty())
		chosen = &available.front();

	if (!chosen)
	{
		lastError = "No synthesizer was found on this PC.";
		logger.Error("No MIDI synthesizer found: OmniMIDI is not installed and Windows reports no MIDI output port");
		Utils::Dialogs::ShowDialog(
			"No MIDI output",
			"Comet found no synthesizer to play through. Install OmniMIDI or a Windows MIDI "
			"synthesizer, then pick it on the Audio settings page.",
			Utils::Dialogs::DialogType::DIALOG_WARNING
		);
		return;
	}

	deviceName = chosen->name;

	if (chosen->winmmId < 0)
		OpenOmniMidi();
	else
		OpenWinMM(chosen->winmmId, chosen->name);
}

bool MIDIOut::OpenOmniMidi()
{
	// The module stays loaded for the life of the process: a driver DLL must not be unloaded
	// while its driver still holds state for this process. Switching synthesizers therefore
	// leaves it in memory and only calls the stream start again.
	if (!omni)
	{
		logger.Info("Loading MIDI out backend (OmniMIDI/KDMAPI)");

		omni = LoadLibraryA("OmniMIDI.dll");
		if (!omni)
		{
			lastError = "OmniMIDI is not installed or not registered.";
			// REFACTOR: the OS error code used to be discarded, leaving only a modal dialog.
			logger.Error("Failed to load OmniMIDI.dll (GetLastError()={})", static_cast<unsigned long>(GetLastError()));
			Utils::Dialogs::ShowDialog(
				"KDMAPI warning",
				"OmniMIDI is not installed or the driver has not been registered. "
				"Pick another synthesizer on the Audio settings page, or install OmniMIDI.",
				Utils::Dialogs::DialogType::DIALOG_WARNING
			);
			return false;
		}
	}

	if (!InitStream || !Send)
	{
		InitStream = (KDMAPI_Init)GetProcAddress(omni, "InitializeKDMAPIStream");
		Send = (KDMAPI_Send)GetProcAddress(omni, "SendDirectData");
	}

	if (!InitStream || !Send)
	{
		lastError = "OmniMIDI is missing the functions Comet needs. Reinstall it.";
		// REFACTOR: name the missing symbol instead of only showing a dialog.
		logger.Error("OmniMIDI.dll is missing KDMAPI symbols (InitStream={}, SendDirectData={})",
			InitStream != nullptr, Send != nullptr);
		Utils::Dialogs::ShowDialog(
			"KDMAPI warning",
			"OmniMIDI was found, but one or more required KDMAPI functions could not be loaded.",
			Utils::Dialogs::DialogType::DIALOG_WARNING
		);

		GuardFreeLibrary(omni);
		omni = nullptr;
		InitStream = nullptr;
		return false;
	}

	// REFACTOR: the stream init result used to be discarded entirely, so a dead KDMAPI stream looked
	// exactly like a working one. KDMAPI_Init returns void, so reaching this point is the only signal;
	// it is logged unconditionally to make that explicit.
	logger.Debug("Calling InitializeKDMAPIStream()");
	if (!GuardInitialize(InitStream))
	{
		lastError = "The OmniMIDI driver faulted while starting. Pick another synthesizer.";
		logger.Error("The MIDI driver faulted while starting its stream. Comet will continue without audio.");
		Send = nullptr;
		return false;
	}

	initialized = true;
	logger.Info("MIDI out initialized (KDMAPI)");
	return true;
}

bool MIDIOut::OpenWinMM(int port, const std::string& name)
{
	logger.Info("Opening MIDI out port {} (\"{}\")", port, name);

	HMIDIOUT handle = nullptr;
	const MMRESULT result = midiOutOpen(&handle, static_cast<UINT>(port), 0, 0, CALLBACK_NULL);
	if (result != MMSYSERR_NOERROR)
	{
		lastError = "\"" + name + "\" could not be opened (code " + std::to_string(static_cast<int>(result)) +
			"). Another program may be using it.";
		logger.Error("midiOutOpen failed on port {} for \"{}\" (code {})", port, name, static_cast<int>(result));
		return false;
	}

	winmm = handle;
	winmmSendFailed = false;
	initialized = true;
	logger.Info("MIDI out initialized (\"{}\")", name);
	return true;
}

MIDIOut::~MIDIOut()
{
	Shutdown();
}

void MIDIOut::Shutdown()
{
	if (winmm)
	{
		// Reset first: closing a port with notes held leaves them sounding on some synths.
		midiOutReset(winmm);
		midiOutClose(winmm);
		winmm = nullptr;
	}

	// TerminateKDMAPIStream is never called. On a real install it faults inside the driver
	// (in its own thread, so the call guard cannot catch it) and the process dies. Comet
	// stops sending instead; OmniMIDI ends the stream when Comet exits.
	initialized = false;
	deviceName.clear();
	winmmSendFailed = false;
	attempted = false;
}

void MIDIOut::SendEvent(uint32_t msg)
{
	if (winmm)
	{
		if (midiOutShortMsg(winmm, msg) != MMSYSERR_NOERROR && !winmmSendFailed)
		{
			// One note can fail while the port is busy; only a repeated failure is worth a line.
			winmmSendFailed = true;
			logger.Error("The MIDI output port \"{}\" rejected a message. Is the synthesizer still running?", deviceName);
		}
		return;
	}

	if (!initialized || !Send) return;

	if (!GuardSend(Send, msg))
	{
		// One fault is enough: stop calling the driver for the rest of the session.
		Send = nullptr;
		std::cout << "The MIDI driver faulted while playing a note. Audio is off for this session." << std::endl;
	}
}

#else

#include <dlfcn.h>
#include <climits>
#include <string>

#if defined(__APPLE__)
#include <mach-o/dyld.h>
#include <cstdint>
#else
#include <unistd.h>
#endif

typedef void (*KDMAPI_Init)();
typedef void (*KDMAPI_Terminate)();
typedef void (*KDMAPI_Send)(uint32_t msg);

#if defined(__APPLE__)
#define OMNI_LIBRARY "libOmniMIDI.dylib"
#else
#define OMNI_LIBRARY "libOmniMIDI.so"
#endif

static void* LoadOmniMIDI()
{
	// try the standard library search path before fallback
	void* handle = dlopen(OMNI_LIBRARY, RTLD_NOW | RTLD_LOCAL);
	if (handle)
		return handle;

	// fall back to the folder the executable lives in
	std::string directory;
#if defined(__APPLE__)
	char buffer[PATH_MAX];
	uint32_t length = sizeof(buffer);
	if (_NSGetExecutablePath(buffer, &length) == 0)
		directory = buffer;
#else
	char buffer[PATH_MAX];
	ssize_t count = readlink("/proc/self/exe", buffer, PATH_MAX - 1);
	if (count > 0)
		directory.assign(buffer, (size_t)count);
#endif

	size_t slash = directory.find_last_of('/');
	if (slash != std::string::npos)
		handle = dlopen((directory.substr(0, slash + 1) + OMNI_LIBRARY).c_str(), RTLD_NOW | RTLD_LOCAL);

	return handle;
}

void MIDIOut::Initialize(const std::string& requested)
{
	if (attempted) return;
	attempted = true;

	lastError.clear();
	deviceName = requested.empty() ? "OmniMIDI (KDMAPI)" : requested;

	logger.Info("Loading MIDI out backend ({})", OMNI_LIBRARY);
	handle = LoadOmniMIDI();
	if (!handle)
	{
		lastError = std::string(OMNI_LIBRARY) + " is not installed.";
		const char* dlError = dlerror();
		logger.Error("Failed to load {}: {}", OMNI_LIBRARY, dlError != nullptr ? dlError : "<no dlerror message>");
		return;
	}

	auto init = (KDMAPI_Init)dlsym(handle, "InitializeKDMAPIStream");
	sendDirectData = (KDMAPI_Send)dlsym(handle, "SendDirectData");
	terminateStream = (KDMAPI_Terminate)dlsym(handle, "TerminateKDMAPIStream");

	if (!init || !sendDirectData || !terminateStream)
	{
		lastError = std::string(OMNI_LIBRARY) + " is missing the functions Comet needs.";
		logger.Error("{} is missing KDMAPI symbols (InitStream={}, SendDirectData={}, TerminateStream={})", OMNI_LIBRARY,
			init != nullptr, sendDirectData != nullptr, terminateStream != nullptr);
		dlclose(handle);
		handle = nullptr;
		sendDirectData = nullptr;
		terminateStream = nullptr;
		return;
	}

	// REFACTOR: KDMAPI_Init is typedef'd as returning void, so there is no result to check here; the
	// call is logged so a silent backend failure can at least be correlated with playback problems.
	init();
	logger.Info("MIDI out initialized (libOmniMIDI)");
}

MIDIOut::~MIDIOut()
{
	Shutdown();
}

void MIDIOut::Shutdown()
{
	if (terminateStream)
		terminateStream();
	if (handle)
		dlclose(handle);

	handle = nullptr;
	sendDirectData = nullptr;
	terminateStream = nullptr;
	deviceName.clear();
	attempted = false;
}

void MIDIOut::SendEvent(uint32_t msg)
{
	if (sendDirectData)
		sendDirectData(msg);
}
#endif
