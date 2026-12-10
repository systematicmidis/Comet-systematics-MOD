#include "Comet.h"
#include "App/MainWindow.h"
#include "Telemetry/CometLog.h"
#include "Telemetry/CrashReporter.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <curl/curl.h>
#include <filesystem>
#include "Utils.h"

#include "Debug/Logger.h"

namespace
{
	static inline Logger::LogCaller logger = Logger::GetCaller("Comet");
}

#ifndef COMET_BUILD_CONFIG
#define COMET_BUILD_CONFIG "unknown"
#endif

#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>   // CommandLineToArgvW (link Shell32.lib, MSVC auto-links it via pragma below)
#pragma comment(lib, "Shell32.lib")
#endif

// CommandLineToArgvW keeps every argument in UTF-16, so a song whose name has kanji or
// superscripts survives the command line; argv is in the ANSI codepage and turns those
// characters into '?' before the loader ever sees the file. Everything is UTF-8 from here.
static std::vector<std::string> GetLaunchArguments(int argc, char** argv)
{
	std::vector<std::string> args;

#ifdef _WIN32
	(void)argc;
	(void)argv;

	int wideArgc = 0;
	LPWSTR* wideArgv = CommandLineToArgvW(GetCommandLineW(), &wideArgc);
	if (wideArgv)
	{
		if (wideArgc > 1)
		{
			args.reserve((size_t)wideArgc - 1);
			for (int i = 1; i < wideArgc; ++i)
			{
				const auto u8 = std::filesystem::path(wideArgv[i]).u8string();
				args.emplace_back(u8.begin(), u8.end());
			}
		}
		LocalFree(wideArgv);
	}
#else
	args.reserve((size_t)(argc > 1 ? argc - 1 : 0));
	for (int i = 1; i < argc; ++i)
		args.emplace_back(argv[i]);
#endif

	return args;
}

// returns the file passed on the command line (absolute, UTF-8), or "" if none
static std::string GetLaunchFile(const std::vector<std::string>& args)
{
	if (args.empty()) return "";

	std::filesystem::path p = Utils::PathFromUtf8(args.front());

	std::error_code ec;
	p = std::filesystem::absolute(p, ec);
	if (ec || !std::filesystem::is_regular_file(p, ec))
	{
		// REFACTOR: was an stderr print; now also carries the filesystem error message.
		logger.Error("Launch file is not usable ({}): {}", p.string(), ec.message());
		return "";
	}

	auto u8 = p.u8string();
	const std::string launchPath(u8.begin(), u8.end());
	logger.Info("Launching with file: {}", launchPath);
	return launchPath;
}

namespace
{
	bool HasArgument(const std::vector<std::string>& args, const char* wanted)
	{
		for (const std::string& arg : args)
		{
			if (arg == wanted)
				return true;
		}

		return false;
	}
}

int main(int argc, char** argv)
{
	// Capture Comet's own console output from the very start so a crash report carries context.
	CometLog::Install();
	logger.Info("\n************** STARTING UP **************\n");

	// --render <output> <input>... renders each file in turn; --headless hides the window,
	// --fps N and --size WxH override the render settings (which otherwise come from config).
	WindowLaunchOptions launchOptions;
	bool renderRequested = false;

	const std::vector<std::string> launchArgs = GetLaunchArguments(argc, argv);

	for (size_t i = 0; i < launchArgs.size(); ++i)
	{
		const std::string& arg = launchArgs[i];
		if (arg == "--render")
		{
			renderRequested = true;
			if (i + 1 < launchArgs.size()) launchOptions.renderOutput = launchArgs[++i];
		}
		else if (arg == "--headless")
			launchOptions.headless = true;
		else if (arg == "--fps" && i + 1 < launchArgs.size())
			launchOptions.renderFPS = std::atoi(launchArgs[++i].c_str());
		else if (arg == "--size" && i + 1 < launchArgs.size())
			std::sscanf(launchArgs[++i].c_str(), "%dx%d", &launchOptions.renderWidth,
				&launchOptions.renderHeight);
		else if (!arg.empty() && arg[0] != '-')
			launchOptions.renderInputs.emplace_back(arg);
	}

	if (renderRequested &&
		(launchOptions.renderOutput.empty() || launchOptions.renderInputs.empty()))
	{
		std::cerr << "Usage: Comet --render <output folder or video> <midi>... [--headless] "
			"[--fps N] [--size WxH]" << std::endl;
		CometLog::Uninstall();
		return 2;
	}

	// A plain file argument still opens that song; --render takes every non-switch argument
	// as an input of its own.
	const std::string launchFile = renderRequested ? std::string() : GetLaunchFile(launchArgs);

	if (!renderRequested)
	{
		launchOptions.renderInputs.clear();
		launchOptions.renderOutput.clear();
		launchOptions.headless = false;
	}

	// After a crash Comet relaunches itself with this flag to upload the queued report. That
	// helper must not open a window, load a config or install crash handlers of its own.
	const bool senderMode = HasArgument(launchArgs, "--send-crash-reports");

	if (!senderMode)
	{
		CrashReporter::Install();

#ifdef _DEBUG
		const char* buildType = "Debug";
#else
		const char* buildType = "Release";
#endif

		CrashReporter::SetAppInfo(COMET_VERSION, buildType, COMET_BUILD_CONFIG);
	}

	// find where Comet is and set the current dir to that so it can find the assets even if it was launched from somewhere else
	std::filesystem::path exeDir = Utils::GetExecutableDirectory();
	if (!exeDir.empty())
	{
		std::error_code ec;
		std::filesystem::current_path(exeDir, ec);
		// REFACTOR: routed through the logger; the app still runs with the inherited cwd on failure.
		if (ec)
			logger.Error("Failed to set the working directory to {}: {}", exeDir.string(), ec.message());
		else
			logger.Debug("Working directory set to {}", exeDir.string());
	}

	if (senderMode)
	{
		const int code = CrashReporter::RunSenderMode();
		CometLog::Uninstall();
		return code;
	}

	CURLcode curlResult = curl_global_init(CURL_GLOBAL_DEFAULT);
	if (curlResult != CURLE_OK)
	{
		// REFACTOR: was an stderr print; libcurl drives the updater, so this failure is fatal.
		logger.Error("Failed to initialize libcurl ({}): {}", static_cast<int>(curlResult), curl_easy_strerror(curlResult));

		CometLog::Uninstall();
		return 1;
	}

	curl_version_info_data* info = curl_version_info(CURLVERSION_NOW);
	// REFACTOR: replaces the two raw std::cout lines below with one leveled line.
	logger.Info("libcurl {} initialized (SSL: {})", info->version, info->ssl_version ? info->ssl_version : "none");

	std::string cometVersion = COMET_VERSION;
	std::string versionSuffix = "";
	
	if (!cometVersion.empty() && cometVersion.back() == 'b')
	{
		cometVersion.pop_back();
		versionSuffix = "-Beta";
	}

	MainWindow mainWindow((std::string("Comet v")+cometVersion+versionSuffix).c_str());
	if (!mainWindow.IsGLReady())
	{
		logger.Error("Graphics subsystem is not ready - aborting startup");
		curl_global_cleanup();
		CometLog::Uninstall();
		return 1;
	}
	launchOptions.midi = launchFile;
	mainWindow.SetLaunchOptions(std::move(launchOptions));

	// Retry anything a previous run couldn't deliver.
	CrashReporter::FlushPendingInBackground();

	logger.Info("Startup complete - entering the main loop");
	mainWindow.Run();
	logger.Info("\n************** SHUTTING DOWN **************\n");

	curl_global_cleanup();
	CometLog::Uninstall();

	return 0;
}
