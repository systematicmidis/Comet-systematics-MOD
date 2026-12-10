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

	bool GuardTerminate(KDMAPI_Terminate fn)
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
}

void MIDIOut::Initialize()
{
	if (attempted) return;
	attempted = true;

	logger.Info("Loading MIDI out backend (OmniMIDI/KDMAPI)");

	omni = LoadLibraryA("OmniMIDI.dll");
	if (!omni)
	{
		// REFACTOR: the OS error code used to be discarded, leaving only a modal dialog.
		logger.Error("Failed to load OmniMIDI.dll (GetLastError()={})", static_cast<unsigned long>(GetLastError()));
		Utils::Dialogs::ShowDialog(
			"KDMAPI warning",
			"OmniMIDI is not installed or the driver has not been registered. "
			"As Comet depends on OmniMIDI for audio, it will continue without it.",
			Utils::Dialogs::DialogType::DIALOG_WARNING
		);
		return;
	}

	InitStream = (KDMAPI_Init)GetProcAddress(omni, "InitializeKDMAPIStream");
	Send = (KDMAPI_Send)GetProcAddress(omni, "SendDirectData");
	End = (KDMAPI_Terminate)GetProcAddress(omni, "TerminateKDMAPIStream");

	if (!InitStream || !Send || !End)
	{
		// REFACTOR: name the missing symbol instead of only showing a dialog.
		logger.Error("OmniMIDI.dll is missing KDMAPI symbols (InitStream={}, SendDirectData={}, TerminateStream={})",
			InitStream != nullptr, Send != nullptr, End != nullptr);
		Utils::Dialogs::ShowDialog(
			"KDMAPI warning",
			"OmniMIDI was found, but one or more required KDMAPI functions could not be loaded.",
			Utils::Dialogs::DialogType::DIALOG_WARNING
		);

		FreeLibrary(omni);
		omni = nullptr;
		InitStream = nullptr;
		Send = nullptr;
		End = nullptr;
		return;
	}

	// REFACTOR: the stream init result used to be discarded entirely, so a dead KDMAPI stream looked
	// exactly like a working one. KDMAPI_Init returns void, so reaching this point is the only signal;
	// it is logged unconditionally to make that explicit.
	logger.Debug("Calling InitializeKDMAPIStream()");
	if (!GuardInitialize(InitStream))
	{
		logger.Error("The MIDI driver faulted while starting its stream. Comet will continue without audio.");

		GuardFreeLibrary(omni);
		omni = nullptr;
		InitStream = nullptr;
		Send = nullptr;
		End = nullptr;
		return;
	}

	initialized = true;
	logger.Info("MIDI out initialized (KDMAPI)");
}

MIDIOut::~MIDIOut()
{
	// Switching audio engine terminates the stream explicitly; at process exit the driver is
	// left alone. OmniMIDI's own TerminateKDMAPIStream has faulted inside MMDevApi while the
	// process was already shutting down, and nothing is left to play by then anyway.
	Shutdown(false);
}

void MIDIOut::Shutdown(bool terminateStream)
{
	const bool terminated = !terminateStream || !(initialized && End) || GuardTerminate(End);
	if (initialized && End && !terminated)
	{
		// The driver's own stream shutdown can fault on a broken install. Nothing is left to
		// play, so this is a note in the log rather than a crashed Comet.
		std::cout << "The MIDI driver faulted while shutting its stream down." << std::endl;
	}

	if (omni && !GuardFreeLibrary(omni))
		std::cout << "The MIDI driver library could not be unloaded." << std::endl;

	omni = nullptr;
	InitStream = nullptr;
	Send = nullptr;
	End = nullptr;
	initialized = false;
	attempted = false;
}

void MIDIOut::SendEvent(uint32_t msg)
{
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
#include <unistd.h>
#include <climits>
#include <string>

typedef void (*KDMAPI_Init)();
typedef void (*KDMAPI_Terminate)();
typedef void (*KDMAPI_Send)(uint32_t msg);

static void* LoadOmniMIDI()
{
	// try the standard library search path before fallback
	void* handle = dlopen("libOmniMIDI.so", RTLD_NOW | RTLD_LOCAL);
	if (handle)
		return handle;

	// fall back to current directory
	char buffer[PATH_MAX];
	ssize_t count = readlink("/proc/self/exe", buffer, PATH_MAX - 1);
	if (count > 0)
	{
		std::string path(buffer, count);
		size_t slash = path.find_last_of('/');
		if (slash != std::string::npos)
		{
			path = path.substr(0, slash + 1) + "libOmniMIDI.so";
			handle = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
		}
	}
	return handle;
}

void MIDIOut::Initialize()
{
	if (attempted) return;
	attempted = true;

	logger.Info("Loading MIDI out backend (libOmniMIDI.so)");
	handle = LoadOmniMIDI();
	if (!handle)
	{
		const char* dlError = dlerror();
		logger.Error("Failed to load libOmniMIDI.so: {}", dlError != nullptr ? dlError : "<no dlerror message>");
		return;
	}

	auto init = (KDMAPI_Init)dlsym(handle, "InitializeKDMAPIStream");
	sendDirectData = (KDMAPI_Send)dlsym(handle, "SendDirectData");
	terminateStream = (KDMAPI_Terminate)dlsym(handle, "TerminateKDMAPIStream");

	if (!init || !sendDirectData || !terminateStream)
	{
		logger.Error("libOmniMIDI.so is missing KDMAPI symbols (InitStream={}, SendDirectData={}, TerminateStream={})",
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
	attempted = false;
}

void MIDIOut::SendEvent(uint32_t msg)
{
	if (sendDirectData)
		sendDirectData(msg);
}
#endif
