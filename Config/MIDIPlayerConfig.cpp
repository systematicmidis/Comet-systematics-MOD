#include "MIDIPlayerConfig.h"
#include <yaml-cpp/yaml.h>
#include "ConfigSection.h"
#include <optional>
#include <fstream>
#include <iostream>
#include "Utils.h"
#include <filesystem>
#include "ConfigUtils.h"
#include <cstdlib>

namespace
{
	// Settings must save without administrator rights when Comet is installed under Program Files.
	// A writable config.yml beside the exe still wins, so the zip build keeps its settings in its
	// own folder; otherwise the user profile is used.
	std::filesystem::path UserConfigPath()
	{
#if defined(_WIN32)
		const wchar_t* appData = _wgetenv(L"APPDATA");
		if (appData != nullptr && appData[0] != L'\0')
			return std::filesystem::path(appData) / L"Comet Systematics MOD" / L"config.yml";
#elif defined(__APPLE__)
		const char* home = std::getenv("HOME");
		if (home != nullptr && home[0] != '\0')
			return std::filesystem::path(home) / "Library" / "Application Support" /
				"Comet Systematics MOD" / "config.yml";
#else
		const char* xdgConfig = std::getenv("XDG_CONFIG_HOME");
		if (xdgConfig != nullptr && xdgConfig[0] != '\0')
			return std::filesystem::path(xdgConfig) / "Comet Systematics MOD" / "config.yml";

		const char* home = std::getenv("HOME");
		if (home != nullptr && home[0] != '\0')
			return std::filesystem::path(home) / ".config" / "Comet Systematics MOD" / "config.yml";
#endif
		return {};
	}

	std::filesystem::path LocalConfigPath()
	{
		return std::filesystem::path(".") / "config.yml";
	}

	bool IsFileWritable(const std::filesystem::path& path)
	{
		std::error_code ec;
		if (!std::filesystem::is_regular_file(path, ec))
			return false;

		std::ofstream probe(path, std::ios::app);
		return probe.is_open();
	}

	bool IsFolderWritable(const std::filesystem::path& folder)
	{
		std::error_code ec;
		const std::filesystem::path probePath = folder / ".comet-write-test";
		std::ofstream probe(probePath, std::ios::out | std::ios::trunc);
		if (!probe.is_open())
			return false;

		probe.close();
		std::filesystem::remove(probePath, ec);
		return true;
	}

	std::filesystem::path ResolveConfigLoadPath()
	{
		const std::filesystem::path local = LocalConfigPath();
		const std::filesystem::path user = UserConfigPath();

		// Portable copy: an existing config file beside the exe that can still be written.
		if (IsFileWritable(local))
			return local;

		std::error_code ec;
		if (!user.empty() && std::filesystem::is_regular_file(user, ec))
			return user;

		// Old install under Program Files: read its config once, then save to the profile.
		if (std::filesystem::is_regular_file(local, ec))
			return local;

		return {};
	}

	std::filesystem::path ResolveConfigSavePath()
	{
		const std::filesystem::path local = LocalConfigPath();
		const std::filesystem::path user = UserConfigPath();

		if (IsFileWritable(local))
			return local;

		std::error_code ec;
		if (!user.empty() && std::filesystem::is_regular_file(user, ec))
			return user;

		// First save in a writable folder (zip build): keep the config beside the exe.
		if (!std::filesystem::exists(local, ec) && IsFolderWritable("."))
			return local;

		if (!user.empty())
			return user;

		return local;
	}
}

void MIDIPlayerConfig::LoadConfigOrDefault()
{
	std::optional<ConfigSection> config;
	try
	{
		const std::filesystem::path path = ResolveConfigLoadPath();
		if (path.empty())
		{
			std::cout << "Failed to load config.yml. Using default config" << std::endl;
			return;
		}

		std::ifstream stream(path, std::ios::in);
		if (!stream.is_open())
		{
			std::cout << "Failed to load config.yml. Using default config" << std::endl;
			return;
		}

		YAML::Node root = YAML::Load(stream);
		config = ConfigSection(root);

		std::optional<ConfigSection> appSec = config->GetSection("app");
		
		if (appSec)
		{
			ConfigApp app;
			app.currThemeID = appSec->GetInt("themeID", 0);
			app.language = appSec->GetString("language", "en-US");

			const YAML::Node recent = root["app"]["recentFiles"];
			if (recent && recent.IsSequence())
			{
				for (const YAML::Node& entry : recent)
				{
					if (!entry.IsScalar()) continue;
					const std::string path = entry.as<std::string>("");
					if (path.empty()) continue;
					app.recentFiles.push_back(path);
					if (app.recentFiles.size() >= ConfigApp::MAX_RECENT_FILES) break;
				}
			}

			this->app = app;
		}

		std::optional<ConfigSection> overlaySec = config->GetSection("overlay");
		if (overlaySec)
		{
			ConfigOverlayInfo overlay;
			overlay.scale = overlaySec->GetFloat("scale", 1.0f);
			overlay.blurBehind = overlaySec->GetBoolean("blurBehind", true);
			overlay.selectedFontPath = overlaySec->GetString("fontPath", "");
			overlay.showDuration = overlaySec->GetBoolean("showDuration", false);
			overlay.showTick = overlaySec->GetBoolean("showTick", true);
			overlay.showTime = overlaySec->GetBoolean("showTime", true);
			overlay.showBpm = overlaySec->GetBoolean("showBpm", true);
			overlay.showNotes = overlaySec->GetBoolean("showNotes", true);
			overlay.showNps = overlaySec->GetBoolean("showNps", true);
			overlay.showPolyphony = overlaySec->GetBoolean("showPolyphony", true);

			{
				std::array<float, 4> bgColRgba{};
				Config::LoadColor(root["overlay"], "background", bgColRgba, overlay.backgroundCol);
				overlay.backgroundCol = ImVec4(bgColRgba[0], bgColRgba[1], bgColRgba[2], bgColRgba[3]);
			}

			{
				std::array<float, 4> txtColRgba{};
				Config::LoadColor(root["overlay"], "text", txtColRgba, overlay.textCol);
				overlay.textCol = ImVec4(txtColRgba[0], txtColRgba[1], txtColRgba[2], 1.0);
			}

			overlay.overlayStyle = static_cast<NoteCounterStyle>(overlaySec->GetInt("style", static_cast<int>(DEFAULT_NOTE_COUNTER_STYLE)));
			overlay.overlayAlignment = static_cast<NoteCounterAlignment>(overlaySec->GetInt("alignment", static_cast<int>(DEFAULT_NOTE_COUNTER_ALIGNMENT)));

			this->overlayInfo = overlay;
		}

		std::optional<ConfigSection> graphSec = config->GetSection("graph");
		if (graphSec)
		{
			ConfigGraph graph;
			graph.enabled = graphSec->GetBoolean("enabled", false);
			graph.separate = graphSec->GetBoolean("separate", false);
			graph.windowSeconds = graphSec->GetFloat("windowSeconds", 10.0f);
			// The settings offer 10-100%, so a stray value from an older config is brought back
			// into range instead of leaving the graph sized off the window.
			graph.widthFraction = std::clamp(graphSec->GetFloat("widthFraction", 0.32f), 0.1f, 1.0f);
			graph.heightFraction = std::clamp(graphSec->GetFloat("heightFraction", 0.40f), 0.1f, 1.0f);
			graph.zoomOutMinSeconds = graphSec->GetFloat("zoomOutMinSeconds", 1.0f);
			graph.zoomOutMaxSeconds = graphSec->GetFloat("zoomOutMaxSeconds", 3.0f);
			graph.alignment = static_cast<NoteCounterAlignment>(graphSec->GetInt("alignment", static_cast<int>(NoteCounterAlignment::TopLeft)));

			{
				std::array<float, 4> npsRgba{};
				Config::LoadColor(root["graph"], "npsColor", npsRgba, graph.npsColor);
				graph.npsColor = ImVec4(npsRgba[0], npsRgba[1], npsRgba[2], 1.0f);
			}

			{
				std::array<float, 4> polyRgba{};
				Config::LoadColor(root["graph"], "polyColor", polyRgba, graph.polyColor);
				graph.polyColor = ImVec4(polyRgba[0], polyRgba[1], polyRgba[2], 1.0f);
			}

			this->graph = graph;
		}

		std::optional<ConfigSection> midiSec = config->GetSection("midi");
		if (midiSec)
		{
			ConfigMIDI midi;
			midi.multithreadedLoading = midiSec->GetBoolean("multithreaded", true);
			midi.timeBasedLoading = midiSec->GetBoolean("timeBased", false);
			midi.loadNotesOnly = midiSec->GetBoolean("loadNotesOnly", false);
			midi.usePlayThread = midiSec->GetBoolean("usePlayThread", true);
			midi.fastDedupe = midiSec->GetBoolean("fastDedupe", false);
			midi.edo31Tuning = midiSec->GetBoolean("edo31Tuning", false);
			midi.showSplashMidi = midiSec->GetBoolean("showSplashMidi", true);
			midi.playSpeed = std::clamp(midiSec->GetFloat("playSpeed", 1.0f), 0.01f, 3.0f);
			midi.cjcmcgPath = midiSec->GetString("cjcmcgPath", "");
			midi.cjcmcgStretch = midiSec->GetBoolean("cjcmcgStretch", false);

			this->midi = midi;
		}

		std::optional<ConfigSection> navigationSec = config->GetSection("navigation");
		if (navigationSec)
		{
			ConfigNavigation navigation;
			navigation.alwaysHideBar = navigationSec->GetBoolean("alwaysHideBar", false);
			navigation.seekForwardSeconds = navigationSec->GetFloat("seekForwardSeconds", 10.0f);
			navigation.seekBackwardSeconds = navigationSec->GetFloat("seekBackwardSeconds", 10.0f);

			this->navigation = navigation;
		}

		std::optional<ConfigSection> multiplierSec = config->GetSection("multiplier");
		if (multiplierSec)
		{
			ConfigMultiplier multiplier;
			multiplier.enabled = multiplierSec->GetBoolean("enabled", false);
			multiplier.value = Utils::NormalizeDecimalDigits(multiplierSec->GetRawString("value", "1"));
			multiplier.melodyNotes = (uint64_t)std::max(0, multiplierSec->GetInt("melodyNotes", 0));
			multiplier.npsPolyBoostThreshold = (uint64_t)std::max(0, multiplierSec->GetInt("npsPolyThreshold", 0));
			multiplier.randomizePresets = multiplierSec->GetBoolean("randomizePresets", false);
			multiplier.multiplyGraph = multiplierSec->GetBoolean("multiplyGraph", true);

			// Per-track weights. Every note packs at most 13 bits of track index, so anything
			// larger is junk.
			const YAML::Node weights = root["multiplier"]["trackWeights"];
			if (weights && weights.IsSequence())
			{
				for (const YAML::Node& entry : weights)
				{
					if (!entry.IsMap()) continue;

					const int track = entry["track"].as<int>(-1);
					const int weight = entry["weight"].as<int>(-1);
					if (track >= 0 && track < 8192 && weight >= 0)
						multiplier.SetTrackWeight((uint16_t)track, (uint16_t)weight);
				}
			}

			// Older configs stored only the tracks the multiplier left alone; weight 0 is exactly
			// that, so a saved selection survives the upgrade.
			const YAML::Node unmultiplied = root["multiplier"]["unmultipliedTracks"];
			if (unmultiplied && unmultiplied.IsSequence())
			{
				for (const YAML::Node& entry : unmultiplied)
				{
					const int track = entry.as<int>(-1);
					if (track >= 0 && track < 8192)
						multiplier.SetTrackWeight((uint16_t)track, 0);
				}
			}

			this->multiplier = multiplier;
		}

		std::optional<ConfigSection> crashSec = config->GetSection("crashReports");
		if (crashSec)
		{
			ConfigCrashReports crashReports;
			crashReports.enabled = crashSec->GetBoolean("enabled", false);
			this->crashReports = crashReports;
		}

		std::optional<ConfigSection> renderSec = config->GetSection("render");
		if (renderSec)
		{
			ConfigRender render;
			render.SetWidth(renderSec->GetInt("width", 1280));
			render.SetHeight(renderSec->GetInt("height", 720));

			render.SetFPSLimit(renderSec->GetInt("fpsLimit", 120));
			render.SetVSync(renderSec->GetBoolean("vsync", true));

			{
				std::array<float, 4> bgColRgba{};
				Config::LoadColor(root["render"], "background", bgColRgba, render.GetBackground());
				render.SetBackground(bgColRgba[0], bgColRgba[1], bgColRgba[2]);
			}

			{
				std::array<float, 4> barColorRgba{};
				Config::LoadColor(root["render"], "bar", barColorRgba, render.GetBarColor());
				render.SetBarColor(barColorRgba[0], barColorRgba[1], barColorRgba[2]);
			}

			render.SetUseColorsFromImage(renderSec->GetBoolean("useImageColors", false));
			render.SetResourcePack(renderSec->GetString("resourcePack", ""));
			render.loopColors = renderSec->GetBoolean("loopColors", true);
			render.shuffleColors = renderSec->GetBoolean("shuffleColors", false);
			render.shuffleSeed = renderSec->GetInt("shuffleSeed", 0);
			render.paletteID = renderSec->GetInt("paletteID", 0);

			render.SetCurrentRenderer(static_cast<RendererType>(renderSec->GetInt("rendererType", 0)));

			std::optional<ConfigSection> keyRangeSec = renderSec->GetSection("keyRange");
			if (keyRangeSec)
			{
				render.SetKeyFirst(keyRangeSec->GetInt("min", 0));
				render.SetKeyLast(keyRangeSec->GetInt("max", 127));
			}

			render.showCounter = renderSec->GetBoolean("showCounter", true);
			render.showStats = renderSec->GetBoolean("showStats", true);

			this->render = render;
		}

		if (root["audio"])
		{
			audioSettings = root["audio"];
		}
		
		if (root["renderers"])
		{
			renderersSettings = root["renderers"];
		}
	}
	catch (...)
	{
		std::cout << "Failed to load config (config.yaml). Using a default config." << std::endl;
	}
}

void MIDIPlayerConfig::SaveConfig()
{
	YAML::Node config;
	config["version"] = 2;

	config["app"]["themeID"] = app.currThemeID;
	config["app"]["language"] = app.language;
	config["app"]["recentFiles"] = YAML::Node(YAML::NodeType::Sequence);
	for (const std::string& recent : app.recentFiles)
		config["app"]["recentFiles"].push_back(recent);

	config["overlay"]["scale"] = overlayInfo.scale;
	config["overlay"]["blurBehind"] = overlayInfo.blurBehind;
	config["overlay"]["fontPath"] = overlayInfo.selectedFontPath;
	config["overlay"]["showDuration"] = overlayInfo.showDuration;
	config["overlay"]["showTick"] = overlayInfo.showTick;
	config["overlay"]["showTime"] = overlayInfo.showTime;
	config["overlay"]["showBpm"] = overlayInfo.showBpm;
	config["overlay"]["showNotes"] = overlayInfo.showNotes;
	config["overlay"]["showNps"] = overlayInfo.showNps;
	config["overlay"]["showPolyphony"] = overlayInfo.showPolyphony;
	config["overlay"]["background"] = Utils::EncodeColor(overlayInfo.backgroundCol);
	config["overlay"]["text"] = Utils::EncodeColor(overlayInfo.textCol);
	config["overlay"]["style"] = static_cast<int>(overlayInfo.overlayStyle);
	config["overlay"]["alignment"] = static_cast<int>(overlayInfo.overlayAlignment);

	config["graph"]["enabled"] = graph.enabled;
	config["graph"]["separate"] = graph.separate;
	config["graph"]["windowSeconds"] = graph.windowSeconds;
	config["graph"]["widthFraction"] = graph.widthFraction;
	config["graph"]["heightFraction"] = graph.heightFraction;
	config["graph"]["zoomOutMinSeconds"] = graph.zoomOutMinSeconds;
	config["graph"]["zoomOutMaxSeconds"] = graph.zoomOutMaxSeconds;
	config["graph"]["alignment"] = static_cast<int>(graph.alignment);
	config["graph"]["npsColor"] = Utils::EncodeColor(graph.npsColor);
	config["graph"]["polyColor"] = Utils::EncodeColor(graph.polyColor);

	config["midi"]["multithreaded"] = midi.multithreadedLoading;
	config["midi"]["timeBased"] = midi.timeBasedLoading;
	config["midi"]["loadNotesOnly"] = midi.loadNotesOnly;
	config["midi"]["usePlayThread"] = midi.usePlayThread;
	config["midi"]["fastDedupe"] = midi.fastDedupe;
	config["midi"]["edo31Tuning"] = midi.edo31Tuning;
	config["midi"]["showSplashMidi"] = midi.showSplashMidi;
	config["midi"]["playSpeed"] = midi.playSpeed;
	config["midi"]["cjcmcgPath"] = midi.cjcmcgPath;
	config["midi"]["cjcmcgStretch"] = midi.cjcmcgStretch;

	config["navigation"]["alwaysHideBar"] = navigation.alwaysHideBar;
	config["navigation"]["seekForwardSeconds"] = navigation.seekForwardSeconds;
	config["navigation"]["seekBackwardSeconds"] = navigation.seekBackwardSeconds;

	config["multiplier"]["enabled"] = multiplier.enabled;
	config["multiplier"]["value"] = multiplier.value;
	config["multiplier"]["melodyNotes"] = (long long)multiplier.melodyNotes;
	config["multiplier"]["npsPolyThreshold"] = (long long)multiplier.npsPolyBoostThreshold;
	config["multiplier"]["randomizePresets"] = multiplier.randomizePresets;
	config["multiplier"]["multiplyGraph"] = multiplier.multiplyGraph;
	config["multiplier"]["trackWeights"] = YAML::Node(YAML::NodeType::Sequence);
	for (const MIDIPlayerConfig::TrackWeight& entry : multiplier.trackWeights)
	{
		YAML::Node node;
		node["track"] = (int)entry.track;
		node["weight"] = (int)entry.weight;
		config["multiplier"]["trackWeights"].push_back(node);
	}

	config["crashReports"]["enabled"] = crashReports.enabled;

	config["render"]["width"] = render.GetWidth();
	config["render"]["height"] = render.GetHeight();
	config["render"]["fpsLimit"] = render.GetFPSLimit();
	config["render"]["vsync"] = render.GetVSync();
	config["render"]["background"] = Utils::EncodeColor(render.GetBackground());
	config["render"]["bar"] = Utils::EncodeColor(render.GetBarColor());
	config["render"]["useImageColors"] = render.GetUseColorsFromImage();
	config["render"]["resourcePack"] = render.GetResourcePack();
	config["render"]["loopColors"] = render.loopColors;
	config["render"]["shuffleColors"] = render.shuffleColors;
	config["render"]["shuffleSeed"] = render.shuffleSeed;
	config["render"]["paletteID"] = render.paletteID;
	config["render"]["rendererType"] = static_cast<int>(render.GetCurrentRenderer());
	config["render"]["keyRange"]["min"] = render.GetKeyFirst();
	config["render"]["keyRange"]["max"] = render.GetKeyLast();

	config["render"]["showCounter"] = render.showCounter;
	config["render"]["showStats"] = render.showStats;

	if (audioSettings.IsDefined())
	{
		config["audio"] = audioSettings;
	}

	if (renderersSettings.IsDefined())
	{
		config["renderers"] = renderersSettings;
	}

	const std::filesystem::path path = ResolveConfigSavePath();
	std::error_code ec;
	if (!path.parent_path().empty())
		std::filesystem::create_directories(path.parent_path(), ec);

	std::ofstream file(path);
	if (file.is_open())
		file << config;
	else
		std::cout << "Failed to write " << path.string() << std::endl;
}