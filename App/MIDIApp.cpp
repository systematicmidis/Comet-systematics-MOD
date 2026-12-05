#include "MIDIApp.h"
#include "MainWindow.h"
#include "../Comet.h"
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include <iostream>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include "../MIDI/AbstractMIDILoader.h"
#include "Render/NoteCounter/AbstractOverlayRenderer.h"
#include <thread>
#include <memory>
#include <cmath>
#include "imgui.h"
#include "backends/imgui_impl_opengl3.h"
#include "FFmpeg/FFmpegCommandBuilder.h"
#include "Utils.h"
#include "../Render/MIDIRendererPFA.h"
#include "../Render/MIDIRendererSynthesia.h"
#include "../Render/MIDIRendererEnhanced.h"
#include "../Render/MIDIRendererChannels.h"
#include "../Render/MIDIRendererMIDITrail.h"
#include "../Render/MIDIRendererVelocities.h"
#include "../Render/MIDIRendererCounter.h"
#include "../Render/MIDIRendererSheetMusic.h"
#include "../Render/MIDIRenderer.h" // Textured renderer + AbstractMIDIRenderer full definition

#include "../ResourcePack/DefaultResourcePack.h"
#include "../ResourcePack/ResourcePackList.h"
#include "ColorPalette/ColorPaletteList.h"
#include "MIDI/MIDILoader.h"
#include "MIDI/MultithreadedMIDILoader.h"
#include "IO/ArchiveLoader.h"
#include "MIDI/CJCMCGChart.h"
#include "../MIDI/Timer/MIDITimer.h"
#include "App/UI/NavigationBar.h"
#include "../Render/RenderView.h"
#include "Render/NoteCounter/NoteCounterRenderer.h"
#include "Render/NoteCounter/StatsOverlayRenderer.h"
#include "Render/NoteCounter/GraphOverlayRenderer.h"
#include "Render/ScoreOverlay.h"
#include "Render/NoteCounter/TrackNoteCounter.h"
#include "MIDI/MIDIDefs.h"
#include "MIDI/MIDISequence.h"
#include "Render/NoteCounter/NoteCounterInfo.h"
#include "Render/BlurredQuadRenderer.h"
#include "FFmpeg/FFmpegPipe.h"
#include "MIDI/Audio/MIDIAudio.h"
#include "MIDI/Audio/PrerenderEngine/PrerenderedEngine.h"
#include "Models.h"
#include "UI/Themes/Themes.h"
#include "Telemetry/CrashReporter.h"
#include <nlohmann/json.hpp>
#include "FontList.h"
#include "Localization/Localization.h"
#include "IntroWatermark.h"
#include "stb_image.h"

namespace
{
	// The Synthesia reference shows its intro bar at 0.72 s and the first note at 6.13 s, so the
	// Synthesia needs 5.4 s of lead-in once the render starts at the bar, so the intro card is
	// long gone before the first note reaches the keys.
	constexpr double SYNTHESIA_MIDI_START_DELAY_SECONDS = 5.4;

	// Reference: Synthesia's first note enters the top of the falling area at 3.617 s and its key
	// is pressed at 6.20 s, a 2.58 s fall. The bar appears at 0.80 s, so relative to the bar the
	// note appears at 2.82 s. The intro card starts at 0 and the MIDI starts at 5.4 s, so the
	// same fall lead puts the first note at 2.82 s while keeping the hit at 5.4 s.
	constexpr double SYNTHESIA_NOTE_FALL_LEAD_SECONDS = 2.58;

	// A compact view of the settings, so a crash log says how the app was configured without
	// needing the whole config.yml.
	std::string BuildSettingsSnapshot(MIDIPlayerConfig& cfg)
	{
		nlohmann::json settings;

		settings["app"]["themeID"] = cfg.app.currThemeID;

		settings["render"]["renderer"] = ToString(cfg.render.GetCurrentRenderer());
		settings["render"]["width"] = cfg.render.GetWidth();
		settings["render"]["height"] = cfg.render.GetHeight();
		settings["render"]["fpsLimit"] = cfg.render.GetFPSLimit();
		settings["render"]["vsync"] = cfg.render.GetVSync();
		settings["render"]["keyRangeMin"] = cfg.render.GetKeyFirst();
		settings["render"]["keyRangeMax"] = cfg.render.GetKeyLast();
		settings["render"]["showCounter"] = cfg.render.showCounter;
		settings["render"]["showStats"] = cfg.render.showStats;
		settings["render"]["loopColors"] = cfg.render.loopColors;
		settings["render"]["paletteID"] = cfg.render.paletteID;

		settings["overlay"]["style"] = static_cast<int>(cfg.overlayInfo.overlayStyle);
		settings["overlay"]["alignment"] = static_cast<int>(cfg.overlayInfo.overlayAlignment);
		settings["overlay"]["scale"] = cfg.overlayInfo.scale;
		settings["overlay"]["showDuration"] = cfg.overlayInfo.showDuration;
		settings["overlay"]["blurBehind"] = cfg.overlayInfo.blurBehind;

		settings["midi"]["multithreaded"] = cfg.midi.multithreadedLoading;
		settings["midi"]["timeBased"] = cfg.midi.timeBasedLoading;
		settings["midi"]["deduplicateLayers"] = cfg.midi.deduplicateLayers;
		settings["midi"]["playSpeed"] = cfg.midi.playSpeed;
		settings["midi"]["loadNotesOnly"] = cfg.midi.loadNotesOnly;
		settings["midi"]["cjcmcgPath"] = cfg.midi.cjcmcgPath;

		settings["navigation"]["alwaysHideBar"] = cfg.navigation.alwaysHideBar;
		settings["navigation"]["seekForwardSeconds"] = cfg.navigation.seekForwardSeconds;
		settings["navigation"]["seekBackwardSeconds"] = cfg.navigation.seekBackwardSeconds;

		settings["multiplier"]["enabled"] = cfg.multiplier.enabled;
		settings["multiplier"]["value"] = cfg.multiplier.value;
		settings["multiplier"]["melodyNotes"] = cfg.multiplier.melodyNotes;
		settings["multiplier"]["npsPolyThreshold"] = cfg.multiplier.npsPolyBoostThreshold;
		settings["multiplier"]["randomizePresets"] = cfg.multiplier.randomizePresets;
		settings["multiplier"]["unmultipliedTracks"] = cfg.multiplier.unmultipliedTracks;

		settings["crashReports"]["enabled"] = cfg.crashReports.enabled;

		return settings.dump(2);
	}
}

void MIDIApp::UpdateCrashContext()
{
	CrashReporter::SetEnabled(config.crashReports.enabled);
	CrashReporter::SetSettingsSnapshot(BuildSettingsSnapshot(config));
}

void MIDIApp::UpdateCrashRuntimeFlags()
{
	CrashReporter::RuntimeFlags flags;
	flags.hasSequence = hasSequence;
	flags.loading = loading.load();
	flags.rendering = rendering.load();
	flags.playing = timer && timer->IsRunning() && !timer->IsPaused();

	CrashReporter::SetRuntimeFlags(flags);
}

MIDIApp::MIDIApp(MainWindow* mainWindow)
{
	config = MIDIPlayerConfig{};
	config.LoadConfigOrDefault();

	localization = std::make_unique<Localization>();
	localization->PreloadLanguages();
	SetLanguage("en-US");

	UpdateCrashContext();

	renderView = std::make_shared<RenderView>();
	timer = std::make_shared<MIDITimer>();
	timer->ChangeSpeed(config.midi.playSpeed);
	navigationBar = std::make_unique<NavigationBar>(this, renderView.get());

	noteCounterInfo = std::make_shared<NoteCounterInfo>();
	overlayTrackCounter = std::make_unique<TrackNoteCounter>();
	// initialize overlays
	overlays.emplace_back(std::make_unique<NoteCounterRenderer>(noteCounterInfo, this));
	overlays.emplace_back(std::make_unique<StatsOverlayRenderer>(this));
	scoreOverlay = std::make_unique<ScoreOverlay>(this);
	overlays.emplace_back(std::make_unique<GraphOverlayRenderer>(this));
	Models::LoadModels();

	this->mainWindow = mainWindow;

	// Bring back the chart picked last session, if it is still there.
	if (!config.midi.cjcmcgPath.empty() && std::filesystem::exists(config.midi.cjcmcgPath))
		LoadCounterSource(config.midi.cjcmcgPath.c_str());
}

MIDIApp::~MIDIApp()
{
	// Stop the timer and drop the audio engines' lookahead queue before the audio settings (and
	// the engines themselves) are torn down, so no note keeps sounding after the window closes.
	if (timer) timer->Pause();
	if (midiAudio) midiAudio->Reset();

	SaveSettings();
	Models::UnloadModels();
}

void MIDIApp::SetLanguage(const std::string& id)
{
	const std::string requested = id.empty() ? "en-US" : id;
	if (!localization)
		localization = std::make_unique<Localization>();

	if (!localization->LoadLanguage(requested))
		localization->LoadLanguage("en-US");

	localizationDirty = true;
}

void MIDIApp::ApplyFilePreset(const std::string& path)
{
	if (!config.rememberFilePresets || path.empty() || !renderer) return;

	auto it = config.filePresets.find(path);
	if (it == config.filePresets.end() || !it->second.IsMap()) return;

	const YAML::Node& preset = it->second;
	const std::string currentKey = renderer->GetSerializationKey();
	const std::string savedKey = preset["rendererKey"] ? preset["rendererKey"].as<std::string>("") : "";
	if (!savedKey.empty() && savedKey != currentKey) return;

	if (preset["rendererSettings"] && preset["rendererSettings"].IsMap())
	{
		config.renderersSettings[currentKey] = preset["rendererSettings"];
		renderer->LoadSettings(preset["rendererSettings"]);
	}

	if (preset["keyFirst"])
		config.render.SetKeyFirst(preset["keyFirst"].as<int>(config.render.GetKeyFirst()));
	if (preset["keyLast"])
		config.render.SetKeyLast(preset["keyLast"].as<int>(config.render.GetKeyLast()));

	if (preset["audioSettings"] && preset["audioSettings"].IsMap() && midiAudio)
	{
		config.audioSettings = preset["audioSettings"];
		midiAudio->LoadSettings(preset["audioSettings"]);
	}
}

void MIDIApp::SaveFilePreset(const std::string& path)
{
	if (!config.rememberFilePresets || path.empty() || !renderer || !hasSequence || pendingRenderer) return;

	YAML::Node preset;
	preset["rendererKey"] = renderer->GetSerializationKey();
	preset["rendererSettings"] = renderer->GetSettings();
	preset["keyFirst"] = config.render.GetKeyFirst();
	preset["keyLast"] = config.render.GetKeyLast();
	if (midiAudio) preset["audioSettings"] = midiAudio->GetSettings();
	config.filePresets[path] = preset;
}

void MIDIApp::SaveSettings()
{
	// Audio and the active renderer own their own settings, so fold them back into the config
	// before writing. Doing this on demand (not just at exit) means the settings survive the app
	// being killed instead of closed.
	if (midiAudio)
	{
		config.audioSettings = midiAudio->GetSettings();
	}
	if (renderer)
	{
		config.renderersSettings[renderer->GetSerializationKey()] = renderer->GetSettings();
	}
	SaveFilePreset(currentMidiPath);
	config.SaveConfig();
}

bool MIDIApp::IsGLReady() const
{
	if (!mainWindow) return false;
	return mainWindow->IsGLReady();
}

std::shared_ptr<AbstractMIDILoader> MIDIApp::CreateLoader(const char* path, const std::string& archiveEntry)
{
	// The mapped loader is the fast one on every file - archives included, because extraction
	// already leaves the MIDI in memory - so it is always used. The loading-thread setting then
	// only decides whether it spreads the tracks over the machine or parses them on this thread.
	auto loader = std::make_shared<MultithreadedMIDILoader>(path);
	loader->SetArchiveEntry(archiveEntry);
	loader->SetWorkerLimit(config.midi.multithreadedLoading ? 0 : 1);

	loader->SetLoadOnlyNotes(config.midi.loadNotesOnly);
	loader->SetLayeredDedupe(config.midi.deduplicateLayers, config.midi.deduplicateLayers, false);

	// The archive reader is the only place the layers themselves can be skipped, and it is static
	// because extraction happens before a loader exists.
	ArchiveLoader::SetRiskyFastDedupe(false);
	return loader;
}

void MIDIApp::LoadMIDI(const char* path, std::string archiveEntry)
{
	std::lock_guard<std::mutex> lock(appMutex);

	if (loading) return;
	UnloadMIDI();
	loading.store(true);

	{
		std::lock_guard<std::mutex> errorLock(loadErrorMutex);
		hasLoadError = false;
		loadError.clear();
	}
	std::shared_ptr<AbstractMIDILoader> loader = CreateLoader(path, archiveEntry);
	prog = loader;

	std::thread([this, loader, pathStr = std::string(path), archiveEntry = std::move(archiveEntry)]() {
		std::shared_ptr<MIDISequence> seq;
		try
		{
			auto* config = this->GetConfig();
			long startMs = static_cast<long>(Utils::GetCurrTime<std::chrono::milliseconds>());
			seq = loader->Load(config->midi.timeBasedLoading);
			long endMs = static_cast<long>(Utils::GetCurrTime<std::chrono::milliseconds>());

			std::cout << "Loaded in " << (endMs - startMs) << "ms" << std::endl;
		}
		catch (const std::bad_alloc&)
		{
			std::cout << "Ran out of memory while loading the MIDI." << std::endl;
			this->SetLoadError("Comet ran out of memory while loading this MIDI. It needs more memory than "
				"this machine has free.");
			this->loading.store(false);
			return;
		}
		catch (const std::runtime_error& e)
		{
			std::cout << "An error occured while loading the MIDI.\n" << e.what() << std::endl;
			this->SetLoadError(e.what());
			this->loading.store(false);
			return;
		}

		bool hasStopped = this->prog->hasStopped.load();

		if (this->prog == loader)
			this->prog = nullptr;

		if (!hasStopped && seq)
		{
			this->pendingTitle = std::filesystem::path(pathStr).filename().string();
			this->pendingArchiveEntry = archiveEntry;
			this->pendingPath = pathStr;
			this->pendingSeq = seq;
			this->hasPendingSeq.store(true);
		}
		
		this->loading.store(false);
	}).detach();
	return;
}

bool MIDIApp::LoadCounterSource(const char* path)
{
	if (path == nullptr || *path == '\0')
		return false;

	try
	{
		std::shared_ptr<CJCMCGChart> chart = CJCMCGChart::LoadFile(path);
		if (!chart)
			return false;

		counterChart = chart;
		counterSourcePath = path;
		counterScan = CounterChartScan{};
		config.midi.cjcmcgPath = path;
		SaveSettings();

		std::cout << "CJCMCG counter source loaded: " << path
			<< " (" << chart->tickCount << " ticks, " << chart->totalNotes << " notes)" << std::endl;
		return true;
	}
	catch (const std::exception& e)
	{
		std::cout << "Failed to load CJCMCG file: " << e.what() << std::endl;
		return false;
	}
}

void MIDIApp::ClearCounterSource()
{
	counterChart.reset();
	counterSourcePath.clear();
	counterScan = CounterChartScan{};
	config.midi.cjcmcgPath.clear();
	SaveSettings();
}

void MIDIApp::SetLoadError(const std::string& message)
{
	std::lock_guard<std::mutex> lock(loadErrorMutex);
	loadError = message;
	hasLoadError = true;
}

bool MIDIApp::ConsumeLoadError(std::string& message)
{
	std::lock_guard<std::mutex> lock(loadErrorMutex);
	if (!hasLoadError) return false;

	message = loadError;
	hasLoadError = false;
	loadError.clear();
	return true;
}

void MIDIApp::UnloadMIDI()
{
	pendingRenderer.reset();
	pendingRendererSequence.reset();
	pendingRendererStartsPlayback = false;
	pendingArchiveEntry.clear();
	if (!hasSequence) return;
	SaveFilePreset(currentMidiPath);
	timer->Pause();
	midiAudio->Reset();
	renderer->UnloadSequence();
	loadedSequence.reset();
	hasSequence = false;
	currentMidiPath.clear();
	mainWindow->SetTitleInfo();

	CrashReporter::ClearMidiInfo();
	UpdateCrashRuntimeFlags();
}

void MIDIApp::UpdatePendingSequence()
{
	if (!hasPendingSeq.exchange(false)) return;

	std::shared_ptr<MIDISequence> seq = pendingSeq;
	pendingSeq.reset();
	loadedSequence = seq;

	// A packed sequence only has the tick-ordered track store, so a renderer that needs per-key
	// lists cannot draw it yet. Keep the user's renderer and build that store on a worker instead
	// of silently replacing it with MIDITrail; the preparation overlay reports the progress.
	const bool deferredLoad = seq->packed && renderer && renderer->UsesMergedNotes()
		&& !seq->IsMergedNotesReady();

	currentMidiPath = pendingPath;
	ApplyFilePreset(currentMidiPath);
	if (deferredLoad)
		DeferPendingSequenceRenderer(seq);
	else
		renderer->LoadSequence(seq.get());
	navigationBar->SetMIDILengthFromSeq(*seq.get());
	noteCounterInfo->ppq.value = seq->resolution;
	hasSequence = true;
	seqLength = seq->CalcLengthMilliseconds() / 1000.0;

	midiAudio->SetSourcePath(pendingPath);
	if (deferredLoad)
	{
		// Start playback with the renderer instead of letting the song run out while the per-key
		// store is still being built.
		pendingRendererStartsPlayback = true;
	}
	else
	{
		midiAudio->Start(seq, this->timer);
		timer->ClearFlags();
		timer->Start(GetPreviewStartTime());
	}
	mainWindow->SetTitleInfo(pendingTitle);

	// kick off the "Now playing" card
	previewIntroStart = Utils::GetCurrTime<std::chrono::microseconds>() / 1000000.0;

	// A crash while this file is open is much easier to reproduce with its details on the report.
	CrashReporter::MidiInfo info;
	info.path = pendingPath;
	info.displayName = pendingTitle;
	info.notes = seq->notes;
	info.lengthTicks = seq->length;
	info.trackCount = seq->trackCount;
	info.noteTrackCount = static_cast<uint16_t>(seq->noteTrackCount);
	info.resolution = seq->resolution;
	info.lengthSeconds = seqLength;
	CrashReporter::SetMidiInfo(info);

	UpdateCrashRuntimeFlags();
}

void MIDIApp::DrawIntroWatermark()
{
	introBlurH = 0.f;
	if (!hasSequence) return;
	// skip if no watermark
	if (rendering && !currentRenderSettings.showWatermark) return;

	Localization* localization = GetLocalization();

	const ImGuiIO& io = ImGui::GetIO();
	const int w = (int)io.DisplaySize.x;
	const int h = (int)io.DisplaySize.y;

	if (config.introCard.artworkPath != introArtPath)
		LoadIntroArtwork();

	// Renders time the card from the exported frame; the preview times it from the load.
	float t;
	std::string label;
	if (rendering)
	{
		// A range export is an excerpt, so a card over its first notes would just be in the way.
		if (currentRenderSettings.renderRange) return;
		if (!config.introCard.enabled) return;
		t = (float)std::max(currentFrame, 0) / (float)currentRenderSettings.fps;
		label = TRANSLATE("watermark.rendered") + std::string(" v") + COMET_VERSION;
	}
	else
	{
		if (!config.introCard.enabled || !config.introCard.showInPreview) return;
		if (previewIntroStart < 0.0) return;
		double now = Utils::GetCurrTime<std::chrono::microseconds>() / 1000000.0;
		t = (float)(now - previewIntroStart);
		label = TRANSLATE("watermark.playing");
	}

	// The card has to be gone by the time the first note lands, so its timeline is squeezed
	// into the renderer's pre-roll instead of always running for the nominal duration.
	const double preroll = rendering
		? (double)currentRenderSettings.midiStartDelay
		: GetPreviewPrerollSeconds();
	const float cardEnd = std::min(config.introCard.duration, (float)preroll);
	if (cardEnd <= 0.05f)
	{
		if (!rendering) previewIntroStart = -1.0;
		return;
	}

	const float cardTime = t * (IntroWatermark::Duration / cardEnd);
	if (cardTime > IntroWatermark::Duration)
	{
		if (!rendering) previewIntroStart = -1.0;
		return;
	}

	const ImU32 accent = Utils::PackRGBA(config.introCard.accent.x, config.introCard.accent.y,
		config.introCard.accent.z, 1.0f, Utils::ABGR);

	const IntroWatermark::Band band = IntroWatermark::Draw(pendingTitle, cardTime, label, w, h,
		(ImTextureID)(uintptr_t)introLogoTex, accent, (ImTextureID)(uintptr_t)introArtTex);

	if (band.active && h > 0)
	{
		introBlurY = 1.0f - band.y1 / (float)h;
		introBlurH = (band.y1 - band.y0) / (float)h;
	}
}

template <typename T>
void MIDIApp::SetRenderer()
{
	static_assert(std::is_base_of_v<AbstractMIDIRenderer, T>, "T must derive from AbstractMIDIRenderer");

	// Renderers create GL objects, so the switch has to happen on the main window's context.
	// A settings dialog lives in its own native window now; defer until the main loop is current.
	GLFWwindow* mainHandle = mainWindow ? mainWindow->GetInternalWindow() : nullptr;
	if (mainHandle && glfwGetCurrentContext() != mainHandle)
	{
		deferredRendererSwitch = [this]() { SetRenderer<T>(); };
		return;
	}

	// A new renderer choice supersedes a conversion that was waiting for the previous one.
	// Save the outgoing choice against the current file before replacing it.
	SaveFilePreset(currentMidiPath);
	// A packed file's load may still be preparing its per-key store. Keep its sequence so this
	// switch still ends up with the loaded song instead of an empty renderer.
	const bool resumeDeferredPlayback = pendingRendererStartsPlayback;
	std::shared_ptr<MIDISequence> deferredSequence = pendingRendererSequence;
	pendingRenderer.reset();
	pendingRendererSequence.reset();

	int width = config.render.GetWidth();
	int height = config.render.GetHeight();
	// hacky but oh well
	for (auto& overlay : overlays)
	{
		overlay->OnResize(width, height);
	}

	// save current renderer settings before destroying it
	if (this->renderer)
	{
		std::string oldKey = this->renderer->GetSerializationKey();
		config.renderersSettings[oldKey] = this->renderer->GetSettings();
	}

	// get renderer's sequence so the new one can automatically load it
	std::shared_ptr<MIDISequence> seq;
	// The renderer keeps only a raw sequence pointer, so alias it without taking ownership.
	if (this->renderer) seq = std::shared_ptr<MIDISequence>(GetRenderer()->GetSequence(), [](MIDISequence*) {});
	if (seq == nullptr) seq = deferredSequence;

	auto newRenderer = std::make_unique<T>(this);
	newRenderer->OnResize(width, height);
	newRenderer->SetNoteCounter(noteCounterInfo);
	newRenderer->Initialize();

	// load new renderer settings IF they exist in config storage
	std::string newKey = newRenderer->GetSerializationKey();
	if (config.renderersSettings[newKey])
	{
		newRenderer->LoadSettings(config.renderersSettings[newKey]);
	}

	// A packed sequence has no mergedNotes yet. Start that on a worker and keep the existing
	// renderer visible until it is ready; this is the difference between a responsive window and
	// several seconds of a frozen one on a spam file.
	if (seq != nullptr && newRenderer->UsesMergedNotes() && !seq->trackNotes.empty()
		&& !seq->IsMergedNotesReady())
	{
		seq->StartMergedNotesPreparation();
		pendingRenderer = std::move(newRenderer);
		pendingRendererSequence = seq;
		return;
	}

	// Carry the per-key index over so switching renderers doesn't rebuild it from millions of
	// notes.
	std::unique_ptr<KeyNoteIndexData> keyIndex =
		this->renderer ? this->renderer->TakeKeyIndexData() : nullptr;

	this->renderer = std::move(newRenderer);
	if (seq != nullptr)
	{
		if (keyIndex) this->renderer->SetKeyIndexData(std::move(keyIndex));
		this->renderer->LoadSequence(seq.get());
	}

	if (resumeDeferredPlayback)
	{
		// The renderer switch replaced the deferred load before it finished, so start the song
		// now that a renderer can draw it.
		pendingRendererStartsPlayback = false;
		if (seq != nullptr)
		{
			midiAudio->SetSourcePath(currentMidiPath);
			midiAudio->Start(seq, timer);
			timer->ClearFlags();
			timer->Start(GetPreviewStartTime());
		}
	}

	if (blurredQuadRenderer)
		blurredQuadRenderer->SetSceneTexture(this->renderer->GetSceneTexture());

	// ensure the colors are properly loaded if using images for colors
	auto* colorList = GetColorList();
	ColorAsset& colorAsset = this->renderer->GetColorAsset();
	if (config.render.GetUseColorsFromImage())
	{
		colorList->SetPalette(config.render.paletteID);
		auto& palette = colorList->GetCurrentPalette();
		colorAsset.LoadColors(palette.palette, config.render.loopColors);
	}

	// shuffle colors!
	if (config.render.shuffleColors) colorAsset.ShuffleColors(config.render.shuffleSeed);
	else colorAsset.RestoreColors();
}

bool MIDIApp::IsProcessingVisuals() const
{
	return hasPendingSeq.load() ||
		(pendingRendererSequence && !pendingRendererSequence->IsMergedNotesReady());
}

bool MIDIApp::IsFileVisualProcessing() const
{
	return hasPendingSeq.load() || (pendingRendererSequence && pendingRendererStartsPlayback);
}

float MIDIApp::GetVisualProcessingProgress() const
{
	return pendingRendererSequence ? pendingRendererSequence->GetMergedNotesProgress() : 0.0f;
}

void MIDIApp::DeferPendingSequenceRenderer(std::shared_ptr<MIDISequence> sequence)
{
	if (sequence == nullptr) return;

	// A previous renderer switch is superseded by this file.
	pendingRenderer.reset();
	pendingRendererSequence.reset();

	std::unique_ptr<AbstractMIDIRenderer> newRenderer;
	switch (config.render.GetCurrentRenderer())
	{
	case RendererType::PFA:
		newRenderer = std::make_unique<MIDIRendererPFA>(this);
		break;
	case RendererType::Synthesia:
		newRenderer = std::make_unique<MIDIRendererSynthesia>(this);
		break;
	case RendererType::Textured:
		newRenderer = std::make_unique<MIDIRenderer>(this);
		break;
	case RendererType::Enhanced:
		newRenderer = std::make_unique<MIDIRendererEnhanced>(this);
		break;
	case RendererType::Channels:
		newRenderer = std::make_unique<MIDIRendererChannels>(this);
		break;
	case RendererType::Velocities:
		newRenderer = std::make_unique<MIDIRendererVelocities>(this);
		break;
	case RendererType::CounterOnly:
		newRenderer = std::make_unique<MIDIRendererCounter>(this);
		break;
	case RendererType::SheetMusic:
		newRenderer = std::make_unique<MIDIRendererSheetMusic>(this);
		break;
	default:
		return;
	}

	const int width = config.render.GetWidth();
	const int height = config.render.GetHeight();
	for (auto& overlay : overlays)
		overlay->OnResize(width, height);

	newRenderer->OnResize(width, height);
	newRenderer->SetNoteCounter(noteCounterInfo);
	newRenderer->Initialize();

	// ApplyFilePreset already stored this file's renderer settings under the serialization key.
	const std::string settingsKey = newRenderer->GetSerializationKey();
	if (config.renderersSettings[settingsKey])
		newRenderer->LoadSettings(config.renderersSettings[settingsKey]);

	sequence->StartMergedNotesPreparation();
	pendingRenderer = std::move(newRenderer);
	pendingRendererSequence = sequence;
}

void MIDIApp::FinishPendingRenderer()
{
	if (!pendingRenderer || !pendingRendererSequence) return;
	if (!pendingRendererSequence->IsMergedNotesReady()) return;

	if (pendingRendererSequence->mergeFailed.load(std::memory_order_acquire))
	{
		pendingRenderer.reset();
		pendingRendererSequence.reset();
		pendingRendererStartsPlayback = false;
		SetLoadError("Comet could not build the per-key render data for this file. It may be too large "
			"for the selected renderer; MIDITrail can play it without that conversion.");
		return;
	}

	auto seq = pendingRendererSequence;
	loadedSequence = seq;

	// Carry the per-key index over so installing the new renderer doesn't rebuild it.
	std::unique_ptr<KeyNoteIndexData> keyIndex =
		this->renderer ? this->renderer->TakeKeyIndexData() : nullptr;

	this->renderer = std::move(pendingRenderer);
	this->pendingRendererSequence.reset();
	if (!this->renderer) return;

	if (keyIndex) this->renderer->SetKeyIndexData(std::move(keyIndex));
	this->renderer->LoadSequence(seq.get());

	if (blurredQuadRenderer)
		blurredQuadRenderer->SetSceneTexture(this->renderer->GetSceneTexture());

	auto* colorList = GetColorList();
	ColorAsset& colorAsset = this->renderer->GetColorAsset();
	if (colorList && config.render.GetUseColorsFromImage())
	{
		colorList->SetPalette(config.render.paletteID);
		auto& palette = colorList->GetCurrentPalette();
		colorAsset.LoadColors(palette.palette, config.render.loopColors);
	}

	if (config.render.shuffleColors) colorAsset.ShuffleColors(config.render.shuffleSeed);
	else colorAsset.RestoreColors();

	if (pendingRendererStartsPlayback)
	{
		pendingRendererStartsPlayback = false;
		midiAudio->SetSourcePath(currentMidiPath);
		midiAudio->Start(seq, timer);
		timer->ClearFlags();
		timer->Start(GetPreviewStartTime());
	}
}

void MIDIApp::ApplyPendingRenderer()
{
	if (!deferredRendererSwitch) return;

	auto fn = std::move(deferredRendererSwitch);
	deferredRendererSwitch = nullptr;
	fn();
}

template void MIDIApp::SetRenderer<MIDIRendererPFA>();
template void MIDIApp::SetRenderer<MIDIRendererSynthesia>();
template void MIDIApp::SetRenderer<MIDIRenderer>();
template void MIDIApp::SetRenderer<MIDIRendererEnhanced>();
template void MIDIApp::SetRenderer<MIDIRendererMIDITrail>();
template void MIDIApp::SetRenderer<MIDIRendererChannels>();
template void MIDIApp::SetRenderer<MIDIRendererVelocities>();
template void MIDIApp::SetRenderer<MIDIRendererCounter>(); // <--- errors here
template void MIDIApp::SetRenderer<MIDIRendererSheetMusic>();

// called after glfw/glad initialization has finished, and is safe to load stuff, such as images, for rendering
void MIDIApp::LoadResources()
{
	themesList = std::make_unique<ThemesList>("./assets/themes");
	themesList->SetThemeAndApply(config.app.currThemeID);
	// Persist the clamped index so a stale config cannot point past the list next launch.
	config.app.currThemeID = themesList->GetCurrentThemeIndex();

	auto defaultPack = DefaultResourcePack::Instance();
	defaultPack->Init();

	// load color palettes
	LoadColorPalettes();

	// load resource packs
	packList = std::make_unique<ResourcePackList>();
	packList->RefreshList();

	int width = config.render.GetWidth();
	int height = config.render.GetHeight();

#ifdef COMET_DEBUG
	std::cout << std::endl << "[MIDIApp] Initializing render engine...\n" << std::endl;
#endif
	RendererType currRenderer = config.render.GetCurrentRenderer();

	switch (currRenderer)
	{
	case RendererType::PFA:
		SetRenderer<MIDIRendererPFA>();
		break;
	case RendererType::Synthesia:
		SetRenderer<MIDIRendererSynthesia>();
		break;
	case RendererType::Textured:
		SetRenderer<MIDIRenderer>();
		break;
	case RendererType::Enhanced:
		SetRenderer<MIDIRendererEnhanced>();
		break;
	case RendererType::MIDITrail:
		SetRenderer<MIDIRendererMIDITrail>();
		break;
	case RendererType::Channels:
		SetRenderer<MIDIRendererChannels>();
		break;
	case RendererType::Velocities:
		SetRenderer<MIDIRendererVelocities>();
		break;
	case RendererType::CounterOnly:
		SetRenderer<MIDIRendererCounter>();
		break;
	case RendererType::SheetMusic:
		SetRenderer<MIDIRendererSheetMusic>();
		break;
	default:
		SetRenderer<MIDIRendererPFA>();
		break;
	}

	blurredQuadRenderer = std::make_unique<BlurredQuadRenderer>();
	blurredQuadRenderer->SetSceneTexture(renderer->GetSceneTexture());

	renderFramebuffer = std::make_unique<Framebuffer>();
	renderFramebuffer->Setup(width, height);
	fullscreenQuad = std::make_unique<Quad>();
	fullscreenQuad->SetShader(SCENE_SHADER);
	fullscreenQuad->SetTransform({ glm::vec3(0.0f), glm::vec2(1.0f) }, false);
#ifdef COMET_DEBUG
	std::cout << std::endl << "[MIDIApp] Render engine initialized\n" << std::endl;
#endif

	// load audio stuff
	midiAudio = std::make_unique<MIDIAudio>();
	midiAudio->LoadSettings(config.audioSettings);
	midiAudio->GetCurrentEngine()->Initialize();

	LoadIntroLogo();
}

void MIDIApp::LoadIntroArtwork()
{
	if (introArtTex != 0)
	{
		glDeleteTextures(1, &introArtTex);
		introArtTex = 0;
	}

	introArtPath = config.introCard.artworkPath;
	if (introArtPath.empty()) return;

	int w = 0, h = 0, channels = 0;
	unsigned char* px = stbi_load(introArtPath.c_str(), &w, &h, &channels, 4);
	if (!px)
	{
		std::cout << "Failed to load intro artwork: " << introArtPath << std::endl;
		return;
	}

	GLuint tex = 0;
	glGenTextures(1, &tex);
	glBindTexture(GL_TEXTURE_2D, tex);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, px);
	stbi_image_free(px);

	introArtTex = tex;
}

void MIDIApp::TrackFrameTime(float dt)
{
	if (dt <= 0.0f || dt > 1.0f) return;

	frameTimes[frameTimeNext] = dt;
	frameTimeNext = (frameTimeNext + 1) % frameTimes.size();
	if (frameTimeCount < frameTimes.size()) frameTimeCount++;
}

double MIDIApp::GetFrameTimeP95Ms() const
{
	if (frameTimeCount == 0) return 0.0;

	std::array<float, 240> sorted = frameTimes;
	std::sort(sorted.begin(), sorted.begin() + frameTimeCount);
	const size_t last = frameTimeCount - 1;
	const size_t target = (size_t)std::ceil((double)frameTimeCount * 0.95);
	const size_t idx = std::min(last, target > 0 ? target - 1 : 0);
	return (double)sorted[idx] * 1000.0;
}

void MIDIApp::LoadIntroLogo()
{
	int w = 0, h = 0, channels = 0;
	unsigned char* px = stbi_load("./assets/icons/icon512.png", &w, &h, &channels, 4);
	if (!px)
	{
		std::cout << "Failed to load intro logo." << std::endl;
		return;
	}

	GLuint tex = 0;
	glGenTextures(1, &tex);
	glBindTexture(GL_TEXTURE_2D, tex);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, px);
	glGenerateMipmap(GL_TEXTURE_2D);
	stbi_image_free(px);

	introLogoTex = tex;
}

void MIDIApp::BuildFontAtlas()
{
	fontList = std::make_unique<FontList>();

	auto& io = ImGui::GetIO();
	io.Fonts->AddFontDefault();

	fontList->RegisterFontsIntoAtlas(io.Fonts, 18.0f);
}

void MIDIApp::LoadColorPalettes()
{
	if (colorList == nullptr)
		colorList = std::make_shared<ColorPaletteList>();
}

MIDISequence* MIDIApp::GetRendererSequence()
{
	AbstractMIDIRenderer* renderer = GetRenderer();
	if (!renderer) return nullptr;
	return renderer->GetSequence();
}

void MIDIApp::Update()
{
	FinishPendingRenderer();
	UpdatePendingSequence();

	if (!renderer)
	{
		glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
		glClear(GL_COLOR_BUFFER_BIT);
		return;
	}

	ImVec4 bgColor = config.render.GetBackground();
	renderFramebuffer->Bind();

	int width = renderFramebuffer->GetWidth();
	int height = renderFramebuffer->GetHeight();

	glViewport(0, 0, width, height);

	float bgAlpha = (rendering && currentRenderSettings.renderTransparencyMask) ? 0.0f : 1.0f;
	glClearColor(bgColor.x, bgColor.y, bgColor.z, bgAlpha);
	glClear(GL_COLOR_BUFFER_BIT);

	if (rendering)
	{
		renderer->Render(1.0 / (double)currentRenderSettings.fps);
	}
	else
	{
		double time = Utils::GetCurrTime<std::chrono::microseconds>() / 1000000.0;
		// Measured start-to-start. Using the time after the render made the counter report
		// 1 / (frame interval + render time), which read as roughly half the real rate.
		if (time > lastFrameTime)
		{
			fps = 1.0 / (time - lastFrameTime);
			TrackFrameTime((float)(time - lastFrameTime));
		}
		renderer->Render(time - lastFrameTime);
		UpdateNoteCounterInfo();
		lastFrameTime = time;
	}

	// make sure the render framebuffer is bound
	renderFramebuffer->Bind();
	{
		{
			ShaderBind blurBind(*BLUR_SHADER);
			BLUR_SHADER->SetFloat("width", width);
			BLUR_SHADER->SetFloat("height", height);
			BLUR_SHADER->SetInt("scene", 0);
		}

		{
			ShaderBind sceneBind(*SCENE_SHADER);
			SCENE_SHADER->SetInt("scene", 0);
		}

		TextureBind sceneTextureBind(renderer->GetSceneTexture(), 0);
		fullscreenQuad->Draw();
	}

	UpdateOverlayRates();

	const bool scoreActive = config.render.showScore ||
		config.render.GetCurrentRenderer() == RendererType::SheetMusic;
	for (auto& overlay : overlays)
	{
		// The score page is the focus when it is on; the counter/stats panels would sit on
		// top of the notation as dark patches, so they are hidden for the score view.
		if (scoreActive) continue;
		if (!overlay->IsShown()) continue;

		glm::vec2 counterResolution = overlay->GetOverlaySize();
		float heightOffset = rendering || !mainWindow->CanShowNavigationBar() ? 0.0 : navigationBar->GetPosition().y + navigationBar->GetResolution().y;
		glm::vec2 counterPos = overlay->GetOverlayPosition();

		if (config.overlayInfo.blurBehind)
			blurredQuadRenderer->Render({ glm::vec3(counterPos.x, counterPos.y, 0.0f), glm::vec2(counterResolution.x, counterResolution.y) });

		overlay->Render(heightOffset);
	}

	// The score is shared by every renderer. The counter/stats panels are skipped while it is
	// on, so nothing dark is left sitting on top of the notation.
	if (scoreOverlay) scoreOverlay->Render();

	// frosted band behind the intro card (ImGui draws the card itself on top later)
	if (introBlurH > 0.f)
		blurredQuadRenderer->Render({ glm::vec3(0.0f, introBlurY, 0.0f), glm::vec2(1.0f, introBlurH) });

	renderFramebuffer->Unbind();

	// render what was in the framebuffer
	{
		int winW, winH;
		GLFWwindow* window = mainWindow->GetInternalWindow();
		glfwGetFramebufferSize(window, &winW, &winH);
		glViewport(0, 0, winW, winH);

		{
			ShaderBind sceneBind(*SCENE_SHADER);
			SCENE_SHADER->SetInt("scene", 0);
		}

		TextureBind sceneTextureBind(renderFramebuffer->GetSceneTexture(), 0);
		fullscreenQuad->Draw();
	}

	if (!rendering)
	{
		if (mainWindow->CanShowNavigationBar())
		{
			// frosted glass effect thingy
			auto size = navigationBar->GetResolution();
			auto pos = navigationBar->GetPosition();

			blurredQuadRenderer->Render({
				glm::vec3(
					pos.x / width,
					1.0f - (pos.y + size.y) / height,
					0.0f
				),
				glm::vec2(
					size.x / width,
					size.y / height
				)
				});

			navigationBar->Draw();
		}

		if (hasSequence && timer->Elapsed() >= seqLength + 3.0 && !timer->IsPaused())
		{
			timer->Pause();
		}
	}
}

void MIDIApp::UpdateOverlayRates()
{
	const MIDISequence* sequence = GetRendererSequence();
	const double playbackSeconds = noteCounterInfo->timeSeconds.value;

	// A loaded chart is the counter/graph source: the MIDI keeps rendering and playing, but the
	// counts come from the chart's timeline. Its ticks are already time-based, so the playhead maps
	// straight to its units. The per-track plain split is about the MIDI's tracks, which the chart
	// doesn't carry, so nothing is treated as plain.
	if (counterChart)
	{
		counterScan.Update(counterChart.get(), playbackSeconds);

		noteCounterInfo->notesPassed.value = counterScan.NotesPassed();
		noteCounterInfo->polyphony.value = counterScan.Polyphony();
		noteCounterInfo->notesPerSecond.value = counterScan.NotesPerSecond();

		plainPlayedNotes = 0;
		plainNotesPerSecond = 0;
		plainPolyphony = 0;
		return;
	}

	// Time-based sequences match the playhead in seconds, the same way the renderers and the note
	// counter do; tick-based ones use the counter's tick.
	const double noteTick = (sequence != nullptr && sequence->timeBased)
		? playbackSeconds * (double)TIME_BASED_MULTIPLIER
		: (double)noteCounterInfo->tick.value;

	overlayTrackCounter->Update(
		sequence,
		playbackSeconds,
		noteTick,
		config.multiplier.unmultipliedTracks,
		true);

	plainPlayedNotes = overlayTrackCounter->PlayedPlain();
	plainNotesPerSecond = overlayTrackCounter->PlainNotesPerSecond();
	plainPolyphony = overlayTrackCounter->PolyphonyPlain();
}

void MIDIApp::UpdateNoteCounterInfo()
{
	audioBuffer = -1.0;
	auto* prAudio = dynamic_cast<PrerenderedEngine*>(GetMIDIAudio()->GetCurrentEngine());
	if (prAudio)
	{
		audioBuffer = prAudio->GetBufferSeconds();
	}
}

void MIDIApp::RegisterInput(InputState& inputState)
{
	if (inputState.keyDown)
	{
		MIDIPlayerConfig* config = GetConfig();

		switch (inputState.key)
		{
		case ImGuiKey_Space:
		{
			if (IsRendering()) return;
			// TODO: ignore when no sequence is loaded
			timer->TogglePause();
			break;
		}
		case ImGuiKey_LeftArrow:
		{
			if (IsRendering()) return;
			double currTime = timer->Elapsed();
			double seekTime = std::max(GetPreviewStartTime(), currTime - config->navigation.seekBackwardSeconds);
			timer->NavigateTo(seekTime);
			break;
		}
		case ImGuiKey_RightArrow:
		{
			if (IsRendering()) return;
			double currTime = timer->Elapsed();
			double seekTime = std::min(seqLength + 5.0, currTime + config->navigation.seekForwardSeconds);
			timer->NavigateTo(seekTime);
			break;
		}
		// seeks to previous tick
		case ImGuiKey_Comma: // <
		{
			if (IsRendering()) return;
			// VERY hacky, lmfao
			MIDISequence* seq = nullptr;
			if (this->renderer) seq = GetRenderer()->GetSequence();
			if (!seq) return;

			TempoMap* tempoMap = seq->GetTempoMap();
			if (!tempoMap) return;

			double currTime = timer->Elapsed();
			long currTick = tempoMap->SecsToTicksFromMap(seq->resolution, currTime);
			timer->NavigateTo(tempoMap->TicksToSecsFromMap(seq->resolution, currTick - 1));
			break;
		}
		case ImGuiKey_Period: // >
		{
			if (IsRendering()) return;

			MIDISequence* seq = nullptr;
			if (this->renderer) seq = GetRenderer()->GetSequence();
			if (!seq) return;

			TempoMap* tempoMap = seq->GetTempoMap();
			if (!tempoMap) return;

			double currTime = timer->Elapsed();
			long currTick = tempoMap->SecsToTicksFromMap(seq->resolution, currTime);
			timer->NavigateTo(tempoMap->TicksToSecsFromMap(seq->resolution, currTick + 1));
			break;
		}
		case ImGuiKey_Enter:
		{
			if (!inputState.alt) return;
			mainWindow->ToggleFullscreen();
			break;
		}
		default:
			break;
		}
	}
	
	GetRenderer()->OnInput(inputState);
}

void MIDIApp::OnResize(int width, int height)
{
	if (rendering) return;

	config.render.SetWidth(width);
	config.render.SetHeight(height);

	if (!renderer)
	{
		std::cout << "Renderer uninitialized!" << std::endl;
		return;
	}
	renderer->OnResize(width, height);
	for (auto& overlay : overlays)
	{
		overlay->OnResize(width, height);
	}
	renderFramebuffer->Resize(width, height);
}

void MIDIApp::RunFrame()
{
	DrawIntroWatermark();

	if (rendering)
	{
		if (ImGui::IsKeyPressed(ImGuiKey_Escape))
		{
			rendering.store(false);
		}

		double effectiveStart = currentRenderSettings.renderRange
			? currentRenderSettings.rangeStart
			: -currentRenderSettings.midiStartDelay;

		double midiTime = effectiveStart + (double)currentFrame / (double)currentRenderSettings.fps;
		this->timer->NavigateTo(midiTime);

		Update();

		double stopTime = currentRenderSettings.renderRange
			? std::min(seqLength + 5.0, currentRenderSettings.rangeEnd)
			: seqLength + 5.0;

		if (!this->rendering || midiTime >= stopTime)
		{
			std::cout << "Rendering complete or stopped!" << std::endl;
			ffmpegPipe->Close();
			this->FinalizeRendering();
			this->timer->NavigateTo(lastSavedTimeSecs);
			return;
		}
	}
	else
	{
		Update();
	}

	UpdateCrashRuntimeFlags();
}

void MIDIApp::CaptureFrame()
{
	if (!this->rendering) return;

	int width = renderFramebuffer->GetWidth(),
		height = renderFramebuffer->GetHeight();

	renderFramebuffer->Bind();
	glViewport(0, 0, width, height);
	if (currentFrame >= 0)
	{
		ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());

		glReadPixels(0, 0, width, height,
			GL_RGBA, GL_UNSIGNED_BYTE, exportPixels.data());
		ffmpegPipe->Write(exportPixels.data(), exportPixels.size());
	}
	renderFramebuffer->Unbind();

	// draw back onto the screen
	{
		int winW, winH;
		GLFWwindow* window = mainWindow->GetInternalWindow();
		glfwGetFramebufferSize(window, &winW, &winH);
		glViewport(0, 0, winW, winH);

		ShaderBind sceneBind(*SCENE_SHADER);
		SCENE_SHADER->SetInt("scene", 0);
		TextureBind sceneTextureBind(renderFramebuffer->GetSceneTexture(), 0);
		fullscreenQuad->Draw();
	}

	currentFrame++;
	if (currentFrame % 10 == 0) std::cout << "Rendered frame " << currentFrame << std::endl;
}

double MIDIApp::GetPreviewPrerollSeconds()
{
	return config.render.GetCurrentRenderer() == RendererType::Synthesia
		? SYNTHESIA_MIDI_START_DELAY_SECONDS
		: 3.0;
}

double MIDIApp::GetPreviewStartTime()
{
	return -GetPreviewPrerollSeconds();
}

void MIDIApp::ApplySynthesiaRenderView()
{
	if (!renderView || hasSavedViewTicks) return;

	savedViewTicks = renderView->viewTicks;
	hasSavedViewTicks = true;

	// viewTicks is a tick window, so convert the reference's seconds to ticks at the song's
	// starting tempo. Time-based sequences store milliseconds * 100 in the same field.
	double ticksPerSecond = 1000.0;
	MIDISequence* seq = GetRendererSequence();
	if (seq != nullptr && !seq->timeBased)
	{
		double bpm = 120.0;
		if (TempoMap* tempoMap = seq->GetTempoMap())
			bpm = tempoMap->GetBPMAtTick(0);

		ticksPerSecond = (double)seq->resolution * bpm / 60.0;
	}

	const long ticks = (long)std::lround(SYNTHESIA_NOTE_FALL_LEAD_SECONDS * ticksPerSecond);
	renderView->viewTicks = std::clamp(ticks, 48L, 7680L);
}

// Will render to a video until cancelled
void MIDIApp::RenderMIDIVideo(const RenderSettings& renderSettings)
{
	RenderSettings settings = renderSettings;

	// A bad resolution must fail before PrepareRendering() allocates the readback buffer.
	const long long maxPixels = 7680LL * 4320LL;
	const long long pixels = (long long)settings.width * (long long)settings.height;
	if (settings.width <= 0 || settings.height <= 0 || pixels > maxPixels)
	{
		SetLoadError("Render resolution is too large. Use 7680x4320 or smaller.");
		return;
	}
	if (config.render.GetCurrentRenderer() == RendererType::Synthesia)
	{
		settings.midiStartDelay = SYNTHESIA_MIDI_START_DELAY_SECONDS;
		ApplySynthesiaRenderView();
	}

	this->lastSavedTimeSecs = this->timer->Elapsed();
	this->currentRenderSettings = settings;

	this->PrepareRendering();
	this->currentFrame = -1; // -1 to account for renderers that might need an extra frame to fully settle

	this->exportPixels.resize((size_t)pixels * 4);

	// setup FFmpeg
	std::string cmd = FFmpegCommandBuilder::BuildFFmpegCommand(settings);
	std::cout << "Running FFmpeg command: " << cmd << std::endl;
	ffmpegPipe = std::make_unique<FFmpegPipe>();
	if (!ffmpegPipe->Open(cmd))
	{
		std::cout << "Failed to open FFmpeg." << std::endl;
		this->FinalizeRendering();
		return;
	}
}

void MIDIApp::PrepareRendering()
{
	std::lock_guard<std::mutex> lock(renderMtx);
	this->rendering = true;

	int previewWidth = 0;
	int previewHeight = 0;
	GLFWwindow* window = mainWindow->GetInternalWindow();
	glfwGetWindowSize(window, &previewWidth, &previewHeight);

	renderer->OnResize(currentRenderSettings.width, currentRenderSettings.height);
	for (auto& overlay : overlays)
	{
		overlay->OnResize(currentRenderSettings.width, currentRenderSettings.height);
	}
	renderFramebuffer->Resize(currentRenderSettings.width, currentRenderSettings.height);

	lastRenderStartTimeMs = (double)(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
	if (!timer->IsPaused()) timer->Pause();
	midiAudio->Mute();
	GetRenderer()->ResetRenderer();
}

void MIDIApp::FinalizeRendering()
{
	std::lock_guard<std::mutex> lock(renderMtx);
	this->rendering = false;

	if (hasSavedViewTicks && renderView)
	{
		renderView->viewTicks = savedViewTicks;
		hasSavedViewTicks = false;
	}

	int winW, winH;
	GLFWwindow* window = mainWindow->GetInternalWindow();
	glfwGetFramebufferSize(window, &winW, &winH);
	config.render.SetWidth(winW);
	config.render.SetHeight(winH);

	renderer->OnResize(winW, winH);
	for (auto& overlay : overlays)
	{
		overlay->OnResize(winW, winH);
	}
	renderFramebuffer->Resize(winW, winH);

	double endRenderTime = (double)(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
	std::cout << "Rendered MIDI in " << Utils::FormatDuration2(endRenderTime - lastRenderStartTimeMs) << "!" << std::endl;

	midiAudio->Unmute();
	GetRenderer()->ResetRenderer();
}