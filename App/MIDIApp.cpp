#include "MIDIApp.h"
#include "MainWindow.h"
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include <iostream>
#include <algorithm>
#include <format>
#include "../MIDI/AbstractMIDILoader.h"
#include "Render/NoteCounter/AbstractOverlayRenderer.h"
#include <thread>
#include <memory>
#include "imgui.h"
#include "imgui_impl_opengl3.h"
#include "FFmpeg/FFmpegCommandBuilder.h"
#include "Utils.h"
#include "../Render/MIDIRendererPFA.h"
#include "../Render/MIDIRendererSynthesia.h"
#include "../Render/MIDIRendererEnhanced.h"
#include "../Render/MIDIRendererChannels.h"
#include "../Render/MIDIRendererMIDITrail.h"
#include "../Render/MIDIRendererVelocities.h"
#include "../Render/MIDIRendererCounter.h"
#include "../Render/MIDIRenderer.h" // Textured renderer + AbstractMIDIRenderer full definition
#include "Render/Renderer/KeyNoteIndexData.h"

#include "../ResourcePack/DefaultResourcePack.h"
#include "../ResourcePack/ResourcePackList.h"
#include "ColorPalette/ColorPaletteList.h"
#include "MIDI/MIDILoader.h"
#include "MIDI/MultithreadedMIDILoader.h"
#include "../MIDI/Timer/MIDITimer.h"
#include "../IO/ArchiveLoader.h"
#include "App/UI/NavigationBar.h"
#include "../Render/RenderView.h"
#include "Render/NoteCounter/NoteCounterRenderer.h"
#include "Render/NoteCounter/StatsOverlayRenderer.h"
#include "Render/NoteCounter/NoteCounterInfo.h"
#include "Render/NoteCounter/GraphOverlayRenderer.h"
#include "Render/NoteCounter/TrackNoteCounter.h"
#include "Render/NoteCounter/CounterChartScan.h"
#include "MIDI/CJCMCGChart.h"
#include <filesystem>
#include "Render/BlurredQuadRenderer.h"
#include "FFmpeg/FFmpegPipe.h"
#include "MIDI/Audio/MIDIAudio.h"
#include "MIDI/Audio/PrerenderEngine/PrerenderedEngine.h"
#include "Models.h"
#include "UI/Themes/Themes.h"
#include "FontList.h"
#include "Localization/Localization.h"
#include "App/Fonts.h"
#include "IntroWatermark.h"
#include "SplashMidi.h"
#include "stb_image.h"

#include "Debug/Logger.h"

namespace
{
	// REFACTOR: one caller per translation unit; Debug/Logger.h stays out of pch.h by design.
	static inline Logger::LogCaller logger = Logger::GetCaller("MIDIApp");
}

MIDIApp::MIDIApp(MainWindow* mainWindow)
{
	// REFACTOR: per-step Debug logging for startup. NOTE: `this->mainWindow` is only assigned at the
	// end of the constructor, so nothing here may dereference it.
	config = MIDIPlayerConfig{};
	logger.Debug("MIDIApp init: loading config");
	config.LoadConfigOrDefault();

	localization = std::make_unique<Localization>();
	logger.Debug("MIDIApp init: preloading languages");
	localization->PreloadLanguages();
	SetLanguage(config.app.language);

	logger.Debug("MIDIApp init: creating render view, timer and navigation bar");
	renderView = std::make_shared<RenderView>();
	timer = std::make_shared<MIDITimer>();
	navigationBar = std::make_unique<NavigationBar>(this, renderView.get());

	noteCounterInfo = std::make_shared<NoteCounterInfo>();
	noteCounterInfo->tick.shown = config.overlayInfo.showTick;
	noteCounterInfo->timeSeconds.shown = config.overlayInfo.showTime;
	noteCounterInfo->bpm.shown = config.overlayInfo.showBpm;
	noteCounterInfo->notesPassed.shown = config.overlayInfo.showNotes;
	noteCounterInfo->notesPerSecond.shown = config.overlayInfo.showNps;
	noteCounterInfo->polyphony.shown = config.overlayInfo.showPolyphony;
	timer->ChangeSpeed(std::clamp((double)config.midi.playSpeed, 0.01, 3.0));
	overlayTrackCounter = std::make_unique<TrackNoteCounter>();
	counterScan = std::make_unique<CounterChartScan>();
	// initialize overlays
	overlays.emplace_back(std::make_unique<NoteCounterRenderer>(noteCounterInfo, this));
	overlays.emplace_back(std::make_unique<StatsOverlayRenderer>(this));
	overlays.emplace_back(std::make_unique<GraphOverlayRenderer>(this));
	logger.Debug("MIDIApp init: loading models");
	Models::LoadModels();

	this->mainWindow = mainWindow;
	logger.Info("MIDIApp initialized");
}

MIDIApp::~MIDIApp()
{
	// A detached loading thread must not outlive the app it reports to. Stop it and give it a
	// moment to unwind before the members it writes are destroyed.
	if (activeLoader && loading.load())
	{
		activeLoader->Stop();
		for (int i = 0; i < 500 && loading.load(); ++i)
			std::this_thread::sleep_for(std::chrono::milliseconds(10));

		// The loading thread is detached and reads the loader, so it cannot be freed from under
		// it. If it is still unwinding after the wait, the process is exiting anyway: let the
		// system reclaim the loader instead of deleting an object a live thread still uses.
		if (loading.load())
			activeLoader.release();
	}

	if (midiAudio)
		timer->Pause();
	SaveSettings();
	if (midiAudio)
		midiAudio->Reset();
	Models::UnloadModels();
}

void MIDIApp::SetLanguage(const std::string& id)
{
	std::string lang = id;
	// REFACTOR: the silent en-US fallback made a missing language impossible to diagnose.
	if (!localization->LanguageExists(id))
	{
		logger.Warn("Language \"{}\" is unavailable - falling back to en-US", id);
		lang = "en-US";
	}

	config.app.language = lang;
	localization->LoadLanguage(lang);
	localizationDirty = true;
}

bool MIDIApp::IsGLReady() const
{
	if (!mainWindow) return false;
	return mainWindow->IsGLReady();
}

std::unique_ptr<AbstractMIDILoader> MIDIApp::CreateLoader(const char* path, const std::string& archiveEntry)
{
	// The mapped loader is the fast one on every file - archives included, because extraction
	// already leaves the MIDI in memory - so it is always used. The loading-thread setting then
	// only decides whether it spreads the tracks over the machine or parses them on this thread.
	auto loader = std::make_unique<MultithreadedMIDILoader>(path);
	loader->SetArchiveEntry(archiveEntry);
	loader->SetWorkerLimit(config.midi.multithreadedLoading ? 0 : 1);
	loader->SetLoadOnlyNotes(config.midi.loadNotesOnly);
	loader->SetLayeredDedupe(true);
	loader->SetEDO31Tuning(config.midi.edo31Tuning);

	// The archive reader is the only place the layers themselves can be skipped, and it is static
	// because extraction happens before a loader exists. Fast DeDupe fills the layer to the size
	// the archive declares, so the notes and the note-block index are the same as a full decode.
	ArchiveLoader::SetRiskyFastDedupe(config.midi.fastDedupe);
	return loader;
}

void MIDIApp::LoadMIDI(const char* path, const std::string& archiveEntry)
{
	std::lock_guard<std::mutex> lock(appMutex);

	if (loading)
	{
		// The previous load is still stopping (for example after Cancel). Starting this
		// one now would have two loaders writing the same sequence, so it waits for that
		// one to stop instead of being silently dropped.
		pendingLoad.waiting = true;
		pendingLoad.path = path;
		pendingLoad.entry = archiveEntry;
		return;
	}

	StartLoadThread(CreateLoader(path, archiveEntry), std::string(path), archiveEntry, false);
}

void MIDIApp::LoadSplashMIDI()
{
	std::lock_guard<std::mutex> lock(appMutex);

	// Only the empty startup window takes the splash song; a load already running owns the
	// loader and is not replaced.
	if (loading || hasSequence)
		return;

	auto loader = std::make_unique<MultithreadedMIDILoader>("");
	loader->SetWorkerLimit(config.midi.multithreadedLoading ? 0 : 1);
	loader->SetLoadOnlyNotes(config.midi.loadNotesOnly);
	loader->SetLayeredDedupe(true);
	// The built-in splash song is a normal 12-tone MIDI, so 31-EDO tuning never changes it.
	loader->SetEDO31Tuning(false);

	StartLoadThread(std::move(loader), std::string(), std::string(), true);
}

void MIDIApp::SetEDO31TuningEnabled(bool on)
{
	if (config.midi.edo31Tuning == on)
		return;

	config.midi.edo31Tuning = on;

	// Re-read the loaded song so the change is heard without opening it again by hand. The
	// built-in splash song has no file to reload, so ReloadMIDIFile leaves it alone.
	if (mainWindow && hasSequence && !rendering && !loading)
		mainWindow->ReloadMIDIFile();
}

void MIDIApp::StartLoadThread(std::unique_ptr<AbstractMIDILoader> newLoader, std::string pathStr,
	std::string entryStr, bool splash)
{
	UnloadMIDI();

	// A sequence left by a load that was replaced must not be applied on top of this one.
	pendingSeq.reset();
	pendingLoadReport = LoadReport{};
	hasPendingSeq.store(false);

	loading.store(true);
	{
		std::lock_guard<std::mutex> errorLock(loadErrorMutex);
		pendingLoadError.clear();
	}

	// The app owns the loader, not the loading thread: the loading dialog reads its progress
	// while the parse runs, so it has to stay alive until the UI has seen the load finish.
	activeLoader = std::move(newLoader);
	AbstractMIDILoader* loader = activeLoader.get();
	prog = loader;

	std::thread([this, loader, pathStr = std::move(pathStr),
		entryStr = std::move(entryStr), splash]() {
		std::unique_ptr<MIDISequence> seq;

		// The report is filled here, where the times are measured, and handed to the UI
		// thread together with the sequence.
		LoadReport report;
		report.path = pathStr;
		report.entry = entryStr;
		report.splash = splash;

		if (splash)
		{
			report.fileBytes = (long long)SplashMidi::Size;
		}
		else
		{
			std::error_code fileError;
			const auto fileSize = std::filesystem::file_size(Utils::PathFromUtf8(pathStr), fileError);
			if (!fileError) report.fileBytes = (long long)fileSize;
		}

		const std::string loadName = splash ? std::string(SplashMidi::Title) : pathStr;

		try
		{
			auto* config = this->GetConfig();
			long startMs = static_cast<long>(Utils::GetCurrTime<std::chrono::milliseconds>());
			seq = splash
				? loader->LoadFromMemory(SplashMidi::Data, SplashMidi::Size, config->midi.timeBasedLoading)
				: loader->Load(config->midi.timeBasedLoading);
			long endMs = static_cast<long>(Utils::GetCurrTime<std::chrono::milliseconds>());

			report.parseMilliseconds = endMs - startMs;
			logger.Info("Loaded {} in {} ms", loadName, report.parseMilliseconds);
		}
		catch (const std::bad_alloc&)
		{
			logger.Error("Failed to load {}: not enough memory for this file", loadName);

			std::lock_guard<std::mutex> errorLock(loadErrorMutex);
			pendingLoadError = "Comet ran out of memory while loading this MIDI. The file is too "
				"large to hold in RAM on this machine. Close other applications to free memory, or "
				"try a smaller version of the file.";

			this->loading.store(false);
			return;
		}
		catch (const std::exception& e)
		{
			logger.Error("Failed to load {}: {}", loadName, e.what());

			std::lock_guard<std::mutex> errorLock(loadErrorMutex);
			pendingLoadError = std::string("This MIDI could not be loaded: ") + e.what();

			this->loading.store(false);
			return;
		}
		catch (...)
		{
			logger.Error("Failed to load {}: unknown error", loadName);

			std::lock_guard<std::mutex> errorLock(loadErrorMutex);
			pendingLoadError = "This MIDI could not be loaded: an unknown error occurred while reading it.";

			this->loading.store(false);
			return;
		}

		bool hasStopped = loader->hasStopped.load();

		if (!hasStopped && seq)
		{
			report.valid = true;
			report.notes = seq->GetNotes();
			report.tracks = (int)seq->trackCount;
			report.noteTracks = seq->noteTrackCount;
			report.resolution = seq->resolution;
			report.tempos = seq->tempos.size();
			report.timeSignatures = seq->timeSignatures.size();
			report.timeBased = seq->timeBased;
			report.lengthSeconds = seq->CalcLengthMilliseconds() / 1000.0;

			const AbstractMIDILoader::LoadDetails& details = loader->GetDetails();
			report.uniqueNotes = details.uniqueNotes;
			report.storedNotes = details.storedNotes;
			report.repeatedTracks = details.repeatedTracks;
			report.entryBytes = details.entryBytes;
			report.mergeBytes = details.mergeBytes;
			report.decodeMilliseconds = details.decodeMs;
			report.mergeMilliseconds = details.mergeMs;
			report.indexMilliseconds = details.indexMs;

			for (size_t key = 0; key < MIDI_KEYS; key++)
			{
				if (seq->mergedNotes[key].Size() > 0)
					report.keysUsed++;
			}

			if (splash)
			{
				this->pendingTitle = SplashMidi::Title;
			}
			else
			{
				const auto titleU8 = Utils::PathFromUtf8(pathStr).filename().u8string();
				this->pendingTitle = std::string(titleU8.begin(), titleU8.end());
			}
			seq->SetSequenceID(MIDISequence::NextSequenceID()); // will be used for rebuilding key index data

			loader->SetName("Building note index...");
			// Phase only - the per-key loop below stays silent for performance.
			logger.Debug("MIDI phase: building the note index");
			auto data = std::make_unique<KeyNoteIndexData>();
			data->sourceSequenceID = seq->GetSequenceID();

			std::atomic<size_t> next{ 0 };
			auto worker = [&] {
				for (size_t k; (k = next.fetch_add(1)) < MIDI_KEYS;)
				{
					const NoteSequence& n = seq->mergedNotes[k];
					data->keyNoteIndices[k].Build(n.tick.data(), n.gate.data(), n.Size());
				}
				};
			std::vector<std::future<void>> fs;
			for (size_t w = 1; w < data->threadPool.WorkerCount(); ++w)
				fs.push_back(data->threadPool.SubmitJobWithFuture(worker));
			worker();
			for (auto& f : fs) f.get();
			this->pendingKeyIndex = std::move(data);

			this->pendingLoadReport = report;
			this->pendingSeq = std::move(seq);
			this->hasPendingSeq.store(true);
			logger.Info("MIDI ready for playback: {}", this->pendingTitle);
		}

		this->loading.store(false);
		}).detach();
	return;
}

void MIDIApp::UnloadMIDI()
{
	if (!hasSequence) return;
	timer->Pause();
	midiAudio->Reset();
	renderer->UnloadSequence();
	pendingSeq.reset();
	hasSequence = false;
	mainWindow->SetTitleInfo();
}

void MIDIApp::StartPendingLoad()
{
	if (!pendingLoad.waiting || loading) return;

	const std::string path = std::move(pendingLoad.path);
	const std::string entry = std::move(pendingLoad.entry);
	pendingLoad = PendingLoad{};

	if (!path.empty())
		LoadMIDI(path.c_str(), entry);
}

void MIDIApp::UpdatePendingSequence()
{
	if (!hasPendingSeq.exchange(false)) return;

	lastLoadReport = pendingLoadReport;

	MIDISequence* seq = pendingSeq.get();
	if (pendingKeyIndex) renderer->SetKeyIndexData(std::move(pendingKeyIndex));
	renderer->LoadSequence(seq);
	navigationBar->SetMIDILengthFromSeq(*seq);
	noteCounterInfo->ppq.value = seq->resolution;
	hasSequence = true;

	// A .CJCMCG counter source belongs to the previous song, so it is dropped here and the
	// configured one (if any) is loaded for this song instead.
	ClearCounterSource();
	if (!config.midi.cjcmcgPath.empty() && std::filesystem::exists(config.midi.cjcmcgPath))
	{
		if (!LoadCounterSource(config.midi.cjcmcgPath.c_str()))
			config.midi.cjcmcgPath.clear();
	}
	seqLength = seq->CalcLengthMilliseconds() / 1000.0;

	try
	{
		midiAudio->Start(seq, this->timer);
	}
	catch (const std::exception& e)
	{
		// Audio is optional: a song still plays visually when its engine cannot start.
		std::cout << "Audio could not start for this song: " << e.what() << std::endl;
	}
	timer->ClearFlags();
	timer->Start(-3.0);
	mainWindow->SetTitleInfo(pendingTitle);

	// kick off the "Now playing" card. The built-in splash song is not announced with it.
	previewIntroStart = lastLoadReport.splash ? -1.0
		: Utils::GetCurrTime<std::chrono::microseconds>() / 1000000.0;

	// The sequence owns every note the renderer and the player read from here on, so the loader
	// and its mapped file are not needed any more. The only case where it stays is a load that
	// was queued while this one was finishing: that already replaced activeLoader and set
	// `loading`, and this must not free the loader that is currently parsing.
	if (!loading.load())
		ReleaseLoader();
}

void MIDIApp::ReleaseLoader()
{
	// The loading dialog asks for the progress pointer on every frame and only uses it on this
	// same thread, so clearing it here (before the loader goes away) means it can never end up
	// reading a loader that has been freed. Nothing else keeps the loader alive: the loading
	// thread is finished with it by the time the sequence is published.
	prog = nullptr;
	activeLoader.reset();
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

	std::string watermarkLabel = std::vformat(
		TRANSLATE(rendering ? "watermark.rendered" : "watermark.playing"),
		std::make_format_args(COMET_VERSION));

	IntroWatermark::Band band;
	if (rendering)
	{
		float t = (float)std::max(currentFrame, 0) / (float)currentRenderSettings.fps;
		band = IntroWatermark::Draw(pendingTitle, t, watermarkLabel, w, h,
			(ImTextureID)(uintptr_t)introLogoTex);
	}
	else if (previewIntroStart >= 0.0)
	{
		double now = Utils::GetCurrTime<std::chrono::microseconds>() / 1000000.0;
		float t = (float)(now - previewIntroStart);
		if (t > IntroWatermark::Duration)
		{
			previewIntroStart = -1.0;
			return;
		}
		band = IntroWatermark::Draw(pendingTitle, t, watermarkLabel, w, h,
			(ImTextureID)(uintptr_t)introLogoTex);
	}

	if (band.active && h > 0)
	{
		introBlurY = 1.0f - band.y1 / (float)h;
		introBlurH = (band.y1 - band.y0) / (float)h;
	}
}

template <typename T>
void MIDIApp::SetRenderer()
{
	GLFWwindow* mainHandle = mainWindow ? mainWindow->GetInternalWindow() : nullptr;
	if (mainHandle && glfwGetCurrentContext() == mainHandle)
		ApplyRenderer<T>();                                    // startup, menu items, shortcuts
	else
		pendingRenderer = [this]() { ApplyRenderer<T>(); };    // called from a dialog's context
}

template <typename T>
void MIDIApp::ApplyRenderer()
{
	static_assert(std::is_base_of_v<AbstractMIDIRenderer, T>, "T must derive from AbstractMIDIRenderer");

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
	MIDISequence* seq = nullptr;
	if (this->renderer) seq = this->renderer->GetSequence();

	// and finally, get old key indices
	std::unique_ptr<KeyNoteIndexData> keyIndexData =
		this->renderer ? this->renderer->TakeKeyIndexData() : nullptr;

	this->renderer = std::make_unique<T>(this);
	this->renderer->OnResize(width, height);
	this->renderer->SetNoteCounter(noteCounterInfo);
	this->renderer->Initialize();

	if (packList)
	{
		auto activePack = packList->GetActivePack();
		if (activePack)
		{
			if (auto* textured = dynamic_cast<MIDIRenderer*>(this->renderer.get()))
				textured->LoadResourcePack(activePack, !config.render.GetUseColorsFromImage());
		}
	}

	// load new renderer settings IF they exist in config storage
	std::string newKey = this->renderer->GetSerializationKey();
	if (config.renderersSettings[newKey])
	{
		this->renderer->LoadSettings(config.renderersSettings[newKey]);
	}

	if (seq != nullptr)
	{
		if (keyIndexData) this->renderer->SetKeyIndexData(std::move(keyIndexData));
		this->renderer->LoadSequence(seq);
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

void MIDIApp::ApplyPendingRenderer()
{
	if (!pendingRenderer) return;
	auto fn = std::move(pendingRenderer);
	pendingRenderer = nullptr;
	fn();
}

#define TEMPLATE_FOR_RENDERERS(name) \
	template void name<MIDIRendererPFA>(); \
	template void name<MIDIRendererSynthesia>(); \
	template void name<MIDIRenderer>(); \
	template void name<MIDIRendererEnhanced>(); \
	template void name<MIDIRendererMIDITrail>(); \
	template void name<MIDIRendererChannels>(); \
	template void name<MIDIRendererVelocities>(); \
	template void name<MIDIRendererCounter>()

TEMPLATE_FOR_RENDERERS(MIDIApp::SetRenderer);
TEMPLATE_FOR_RENDERERS(MIDIApp::ApplyRenderer);

#undef TEMPLATE_FOR_RENDERERS

// called after glfw/glad initialization has finished, and is safe to load stuff, such as images, for rendering
void MIDIApp::LoadResources()
{
	themesList = std::make_unique<ThemesList>("./assets/themes");
	themesList->SetThemeAndApply(config.app.currThemeID);

	auto defaultPack = DefaultResourcePack::Instance();
	defaultPack->Init();

	// load color palettes
	LoadColorPalettes();

	// load resource packs
	packList = std::make_unique<ResourcePackList>();
	packList->RefreshList();
	if (!config.render.GetResourcePack().empty())
	{
		const auto& packs = packList->GetPackList();
		for (size_t i = 0; i < packs.size(); ++i)
		{
			if (packs[i] && config.render.GetResourcePack() == packs[i]->GetName())
			{
				packList->SwitchPack(i);
				break;
			}
		}
	}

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

void MIDIApp::LoadIntroLogo()
{
	int w = 0, h = 0, channels = 0;
	unsigned char* px = stbi_load("./assets/icons/icon512.png", &w, &h, &channels, 4);
	if (!px)
	{
		// REFACTOR: non-fatal resource miss, so Warn rather than Error; routed through the logger.
		logger.Warn("Failed to load the intro logo (assets/icons/icon512.png) - skipping the intro image");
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

	// 1. default UI font (18px so it matches the CJK font), then CJK fallback
	ImFontConfig defCfg;
	defCfg.SizePixels = 18.0f;
	io.Fonts->AddFontDefault(&defCfg);
	Fonts::MergeI18nFonts(18.0f);

	// 2. each user-selectable font, each followed by its own CJK fallback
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
	StartPendingLoad();
	UpdatePendingSequence();

	// A load that failed or was cancelled has nothing to apply. Once it has stopped it is
	// released here as well, so a damaged file does not keep its buffers for the session.
	if (activeLoader && !loading.load())
		ReleaseLoader();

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

	// Measure the plain part of the counter before any overlay reads it, so the counter and the
	// graph always show the same numbers.
	UpdateOverlayRates();

	for (auto& overlay : overlays)
	{
		if (!overlay->IsShown()) continue;

		glm::vec2 counterResolution = overlay->GetOverlaySize();
		float heightOffset = rendering || !mainWindow->CanShowNavigationBar() ? 0.0 : navigationBar->GetPosition().y + navigationBar->GetResolution().y;
		glm::vec2 counterPos = overlay->GetOverlayPosition();

		if (config.overlayInfo.blurBehind)
			blurredQuadRenderer->Render({ glm::vec3(counterPos.x, counterPos.y, 0.0f), glm::vec2(counterResolution.x, counterResolution.y) });

		overlay->Render(heightOffset);
	}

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

void MIDIApp::SaveSettings()
{
	if (midiAudio)
		config.audioSettings = midiAudio->GetSettings();
	if (renderer)
		config.renderersSettings[renderer->GetSerializationKey()] = renderer->GetSettings();
	if (noteCounterInfo)
	{
		config.overlayInfo.showTick = noteCounterInfo->tick.shown;
		config.overlayInfo.showTime = noteCounterInfo->timeSeconds.shown;
		config.overlayInfo.showBpm = noteCounterInfo->bpm.shown;
		config.overlayInfo.showNotes = noteCounterInfo->notesPassed.shown;
		config.overlayInfo.showNps = noteCounterInfo->notesPerSecond.shown;
		config.overlayInfo.showPolyphony = noteCounterInfo->polyphony.shown;
	}
	if (packList)
	{
		auto activePack = packList->GetActivePack();
		if (activePack)
			config.render.SetResourcePack(activePack->GetName());
	}
	config.SaveConfig();
}

void MIDIApp::UpdateOverlayRates()
{
	plainPlayedNotes = 0;
	plainNotesPerSecond = 0;
	plainPolyphonyNotes = 0;

	const double seconds = timer ? timer->Elapsed() : 0.0;

	MIDISequence* seq = GetRendererSequence();

	// A loaded chart drives the counter and the graph, whatever the MIDI's own notes are.
	if (counterChart && counterScan)
	{
		// A chart authored against another cut of the song has its own timeline; stretch it onto
		// this song's so the counter keeps up with the video.
		double chartSeconds = seconds;
		if (config.midi.cjcmcgStretch && seq != nullptr)
		{
			const double songSeconds = seq->CalcLengthMilliseconds() / 1000.0;
			const double chartTotal = counterChart->LengthSeconds();
			if (songSeconds > 0.5 && chartTotal > 0.5)
				chartSeconds = seconds * (chartTotal / songSeconds);
		}

		counterScan->Update(counterChart.get(), chartSeconds);

		noteCounterInfo->notesPassed = counterScan->NotesPassed();
		noteCounterInfo->notesPerSecond = counterScan->NotesPerSecond();
		noteCounterInfo->polyphony = counterScan->Polyphony();
		return;
	}

	if (seq == nullptr || overlayTrackCounter == nullptr)
		return;

	RebuildOverlayWeights(seq);

	// With every track at 1x and no repeats the renderers' own count is already exact, so the
	// walker stays off and an ordinary file costs nothing.
	if (!NeedsWeightedCounts())
		return;

	// The track counter walks NoteSequence::tick, so the playhead is converted into the same
	// units the renderers count in (ticks normally, scaled ticks for time-based loading).
	double threshold = 0.0;
	if (TempoMap* map = seq->GetTempoMap())
		threshold = map->SecsToTicksFromMap(seq->resolution, seconds);

	overlayTrackCounter->Update(seq, seq->GetSequenceID(), seconds, threshold, overlayTrackShares,
		noteCounterInfo->polyphony.shown);

	const uint64_t plain = overlayTrackCounter->PlayedPlain();

	// The counter's own formula is (count - plain) x multiplier + plain, so feeding it the weighted
	// count with the plain share separated gives every track its own factor.
	noteCounterInfo->notesPassed = overlayTrackCounter->PlayedWeighted() + plain;
	noteCounterInfo->notesPerSecond = overlayTrackCounter->NotesPerSecondWeighted()
		+ overlayTrackCounter->NotesPerSecondPlain();
	noteCounterInfo->polyphony = overlayTrackCounter->PolyphonyWeighted()
		+ overlayTrackCounter->PolyphonyPlain();

	plainPlayedNotes = plain;
	plainNotesPerSecond = overlayTrackCounter->NotesPerSecondPlain();
	plainPolyphonyNotes = overlayTrackCounter->PolyphonyPlain();
}

void MIDIApp::RebuildOverlayWeights(MIDISequence* sequence)
{
	const uint64_t sequenceID = sequence->GetSequenceID();
	if (sequence == overlayWeightsSequence && sequenceID == overlayWeightsSequenceID
		&& config.multiplier.trackWeights == overlayWeightsConfig)
		return;

	overlayWeightsSequence = sequence;
	overlayWeightsSequenceID = sequenceID;
	overlayWeightsConfig = config.multiplier.trackWeights;

	const size_t trackCount = std::max<size_t>(1, sequence->noteTrackCount);
	overlayTrackShares.assign(trackCount, TrackNoteShare{});

	// Each track's full original note count is spread over its stored notes. This keeps the
	// playback and audio deduplicated while the counter still reaches the original MIDI count.
	const std::vector<uint32_t>& multiplicity = sequence->noteTrackMultiplicity;
	const std::vector<uint64_t>& original = sequence->noteTrackOriginalNotes;
	const std::vector<uint64_t>& stored = sequence->noteTrackStoredNotes;

	// Older loader paths did not fill the stored counts; count them once in that case.
	std::vector<uint64_t> storedFallback;
	if (stored.size() < trackCount)
	{
		storedFallback.assign(trackCount, 0);
		for (const NoteSequence& notes : sequence->mergedNotes)
		{
			const size_t count = notes.Size();
			for (size_t i = 0; i < count; ++i)
			{
				const uint16_t track = notes.GetTrack(i);
				if (track < storedFallback.size())
					storedFallback[track]++;
			}
		}
	}
	const std::vector<uint64_t>& storedSource = stored.size() >= trackCount ? stored : storedFallback;

	for (size_t track = 0; track < trackCount; ++track)
	{
		const uint64_t storedCount = track < storedSource.size() ? storedSource[track] : 0;

		uint64_t originalCount = 0;
		if (track < original.size())
		{
			originalCount = original[track];
		}
		else
		{
			const uint64_t copies = track < multiplicity.size() && multiplicity[track] > 0
				? multiplicity[track] : 1;
			originalCount = storedCount * copies;
		}

		const uint64_t weightForTrack = (uint64_t)config.multiplier.WeightFor((uint16_t)track);
		TrackNoteShare share{};
		share.storedNotes = storedCount;
		if (storedCount > 0)
		{
			if (weightForTrack == 0)
			{
				share.plainQuotient = originalCount / storedCount;
				share.plainRemainder = originalCount % storedCount;
			}
			else
			{
				const uint64_t weightedTotal = originalCount > UINT64_MAX / weightForTrack
					? UINT64_MAX : originalCount * weightForTrack;
				share.weightedQuotient = weightedTotal / storedCount;
				share.weightedRemainder = weightedTotal % storedCount;
			}
		}
		overlayTrackShares[track] = share;
	}
}

bool MIDIApp::NeedsWeightedCounts() const
{
	return (overlayWeightsSequence != nullptr && overlayWeightsSequence->HasRepeatedTracks())
		|| config.multiplier.HasTrackWeights();
}

std::string MIDIApp::TakeLoadError()
{
	std::lock_guard<std::mutex> lock(loadErrorMutex);
	std::string error = std::move(pendingLoadError);
	pendingLoadError.clear();
	return error;
}

bool MIDIApp::LoadCounterSource(const char* path)
{
	if (path == nullptr || path[0] == '\0')
		return false;

	try
	{
		std::shared_ptr<CJCMCGChart> chart = CJCMCGChart::LoadFile(path);
		if (!chart)
			return false;

		counterChart = chart;
		counterSourcePath = path;
		counterSourceWarning.clear();

		// A chart made for a different cut of the song drifts away from the video without saying
		// anything, so say it here and offer the stretch on the settings page.
		if (MIDISequence* seq = GetRendererSequence())
		{
			const double songSeconds = seq->CalcLengthMilliseconds() / 1000.0;
			const double chartSeconds = chart->LengthSeconds();
			const double difference = chartSeconds > songSeconds ? chartSeconds - songSeconds
				: songSeconds - chartSeconds;

			if (songSeconds > 0.5 && chartSeconds > 0.5 && difference > std::max(0.5, songSeconds * 0.01))
			{
				counterSourceWarning = "This chart is " + Utils::FormatDuration2(chartSeconds * 1000.0)
					+ " long but the song is " + Utils::FormatDuration2(songSeconds * 1000.0)
					+ ". Stretch the chart to the song, or pick the chart made for this cut.";
			}
		}

		if (counterScan)
			counterScan->Update(chart.get(), 0.0);

		std::cout << "CJCMCG counter source loaded: " << path << '\n';
		return true;
	}
	catch (const std::exception& e)
	{
		std::cout << "Failed to load CJCMCG file: " << e.what() << '\n';
		return false;
	}
}

void MIDIApp::ClearCounterSource()
{
	counterChart.reset();
	counterSourcePath.clear();
	counterSourceWarning.clear();
	if (counterScan)
		counterScan->Update(nullptr, 0.0);
}

void MIDIApp::UpdateNoteCounterInfo()
{
	double time = Utils::GetCurrTime<std::chrono::microseconds>() / 1000000.0;
	fps = 1.0 / (time - lastFrameTime);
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
			double seekTime = std::max(-3.0, currTime - config->navigation.seekBackwardSeconds);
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

// Will render to a video until cancelled
void MIDIApp::RenderMIDIVideo(const RenderSettings& renderSettings)
{
	this->lastSavedTimeSecs = this->timer->Elapsed();
	this->currentRenderSettings = renderSettings;

	this->PrepareRendering();
	this->currentFrame = -1; // -1 to account for renderers that might need an extra frame to fully settle

	this->exportPixels.resize(renderSettings.width * renderSettings.height * 4);

	// setup FFmpeg
	std::string cmd = FFmpegCommandBuilder::BuildFFmpegCommand(renderSettings);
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