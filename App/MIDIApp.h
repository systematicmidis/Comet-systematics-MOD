#pragma once

#include "../Config/MIDIPlayerConfig.h"
#include "../Render/NoteCounter/TrackNoteCounter.h"
#include "VideoRender/RenderSettings.h"

#include <memory>
#include <mutex>
#include <atomic>
#include <vector>
#include <cstdint>
#include <type_traits>

class MainWindow;
class ThemesList;
class FontList;
class AbstractMIDIRenderer;
class AbstractOverlayRenderer;
class NavigationBar;
class NoteCounterInfo;
class NoteCounterRenderer;
class BlurredQuadRenderer;
class ResourcePackList;
class ColorPaletteList;
class RenderView;
class Progress;
class MIDITimer;
class MIDIAudio;
class Framebuffer;
class Quad;
class FFmpegPipe;
class AbstractMIDILoader;
class MIDISequence;
class Localization;
class GraphOverlayRenderer;
class CounterChartScan;
struct CJCMCGChart;

// Matches Dear ImGui's `enum ImGuiKey : int { ... };` declaration exactly
// (name, underlying type, non-class enum) so we can use it here without
// pulling in the rest of imgui.h.
enum ImGuiKey : int;

struct InputState;
struct KeyNoteIndexData;

class MIDIApp
{
public:
	MIDIApp(MainWindow* mainWindow);
	~MIDIApp();

	AbstractMIDIRenderer* GetRenderer()
	{
		return renderer.get(); // unique_ptr<T>::get() is fine with incomplete T
	}

	template <typename T>
	void SetRenderer();

	template <typename T>
	void ApplyRenderer();

	void ApplyPendingRenderer();
	std::function<void()> pendingRenderer;

	bool IsGLReady() const;
	void LoadResources();
	void LoadColorPalettes();
	void LoadMIDI(const char* path, const std::string& archiveEntry = {});
	// Loads the built-in splash MIDI (see App/SplashMidi.h) from memory. Used once at startup.
	void LoadSplashMIDI();
	void UnloadMIDI();
	void UpdatePendingSequence();
	void RenderMIDIVideo(const RenderSettings& renderSettings);
	void RegisterInput(InputState& inputState);

	// Writes config.yml now. Called when the user applies settings and again on exit, so a kill
	// rather than a clean close can't lose the changes made in the dialog.
	void SaveSettings();

	Localization* GetLocalization() { return localization.get(); }
	void SetLanguage(const std::string& id);
	[[nodiscard]] const bool WasLocalizationDirty()
	{
		return std::exchange(localizationDirty, false);
	}

	MIDISequence* GetRendererSequence();
	MIDIAudio* GetMIDIAudio() { return midiAudio.get(); }
	ThemesList* GetThemeList() { return themesList.get(); }
	FontList* GetFontList() { return fontList.get(); }
	NoteCounterInfo* GetNoteCounterInfo() { return noteCounterInfo.get(); }
	MIDIPlayerConfig* GetConfig() { return &config; }

	// Fast DeDupe for archive layers. Saved in config.yml; a layer that is not a true repeat is
	// still read in full, so the notes and the note-block index can never change.
	bool IsFastDedupeEnabled() const { return config.midi.fastDedupe; }
	void SetFastDedupeEnabled(bool on) { config.midi.fastDedupe = on; }

	// 31-EDO tuning (MIDI note numbers are 31-EDO steps, as in PFAviz++). Saved in config.yml.
	bool IsEDO31TuningEnabled() const { return config.midi.edo31Tuning; }
	void SetEDO31TuningEnabled(bool on);
	RenderView* GetRenderView() { return renderView.get(); }
	std::shared_ptr<MIDITimer> GetTimer() { return timer; }
	Progress* GetProgress() { return prog; }
	ResourcePackList* GetPackList() { return packList.get(); }
	ColorPaletteList* GetColorList() { return colorList.get(); }
	NavigationBar* GetNavigationBar() { return navigationBar.get(); }
	std::string GetLastLoadedMIDIName() const { return pendingTitle; }
	// Shared GL texture of assets/icons/icon512.png (the window icon / intro logo), for dialogs.
	unsigned int GetIntroLogoTexture() const { return introLogoTex; }

	// What the last load found, for File > Load report. The numbers are measured once
	// the sequence is ready, so they are exactly the ones the renderer plays.
	struct LoadReport
	{
		bool valid = false;
		std::string path;
		std::string entry;
		long long fileBytes = 0;
		long long parseMilliseconds = 0;
		long long notes = 0;
		int tracks = 0;
		size_t noteTracks = 0;
		size_t keysUsed = 0;
		double lengthSeconds = 0.0;
		int resolution = 0;
		size_t tempos = 0;
		size_t timeSignatures = 0;
		bool timeBased = false;
		bool splash = false; // loaded from the built-in splash data, not from a file

		// What the repeats did to the load: how many notes the distinct tracks hold, how many were
		// counted, and how many had to be stored.
		uint64_t uniqueNotes = 0;
		uint64_t storedNotes = 0;
		uint32_t repeatedTracks = 0;
		uint64_t entryBytes = 0;
		uint64_t mergeBytes = 0;
		long long decodeMilliseconds = 0;
		long long mergeMilliseconds = 0;
		long long indexMilliseconds = 0;
	};

	const LoadReport& GetLastLoadReport() const { return lastLoadReport; }

	// A load that failed (out of memory, damaged file, ...) hands its reason over here. The
	// UI shows it as a normal message, so a bad file can no longer abort the process.
	std::string TakeLoadError();

	// How much of each counter metric came from tracks the multiplier leaves alone. Measured
	// once per frame so the counter and the Graph overlay show exactly the same numbers.
	uint64_t GetPlainPlayedNotes() const { return plainPlayedNotes; }
	uint64_t GetPlainNotesPerSecond() const { return plainNotesPerSecond; }
	uint64_t GetPlainPolyphony() const { return plainPolyphonyNotes; }

	// Optional .CJCMCG chart that drives the counter and the graph instead of the MIDI's notes.
	bool LoadCounterSource(const char* path);
	void ClearCounterSource();
	const std::string& GetCounterSourcePath() const { return counterSourcePath; }
	const CJCMCGChart* GetCounterChart() const { return counterChart.get(); }
	// Set when the loaded chart's timeline does not match this song, so the settings page can warn
	// instead of letting the counter drift away from the video.
	const std::string& GetCounterSourceWarning() const { return counterSourceWarning; }

	const RenderSettings& GetCurrentRenderSettings() const { return currentRenderSettings; }

	const double GetFPS() const
	{
		return fps;
	}
	const double GetAudioBufferSeconds() const
	{
		return audioBuffer;
	}

	bool IsLoading() const { return loading.load(); }
	bool IsRendering() const { return rendering.load(); }

	void BuildFontAtlas();

	void Update();
	void UpdateNoteCounterInfo();
	void RunFrame();
	void CaptureFrame();
	void OnResize(int width, int height);

	// Body lives in MIDIApp.cpp: constructs the archive-aware multithreaded loader.
	std::unique_ptr<AbstractMIDILoader> CreateLoader(const char* path, const std::string& archiveEntry);

	bool hasSequence = false;
	std::atomic_bool rendering = false;
	double seqLength = 0.0;
private:
	MainWindow* mainWindow;
	MIDIPlayerConfig config;

	std::unique_ptr<Localization> localization;
	bool localizationDirty = false;

	std::unique_ptr<ThemesList> themesList;
	std::unique_ptr<FontList> fontList;
	std::unique_ptr<AbstractMIDIRenderer> renderer;
	std::vector<std::unique_ptr<AbstractOverlayRenderer>> overlays;
	std::unique_ptr<NavigationBar> navigationBar;
	std::shared_ptr<NoteCounterInfo> noteCounterInfo;
	// std::unique_ptr<NoteCounterRenderer> noteCounterRenderer;
	std::unique_ptr<BlurredQuadRenderer> blurredQuadRenderer; // for everything including note counter background, etc.
	std::unique_ptr<ResourcePackList> packList;
	std::shared_ptr<ColorPaletteList> colorList;
	std::shared_ptr<RenderView> renderView;
	Progress* prog = nullptr;
	std::shared_ptr<MIDITimer> timer;
	std::unique_ptr<MIDIAudio> midiAudio;

	// MOD: note farming (multiplier) support. The track counter weighs every stored note (its track's
	// weight times its repeat count, both folded into one number), the chart scan drives the counter
	// when a .CJCMCG source is loaded, and the graph overlay plots the same numbers the counter shows.
	void UpdateOverlayRates();
	void RebuildOverlayWeights(MIDISequence* sequence);
	bool NeedsWeightedCounts() const;
	std::unique_ptr<TrackNoteCounter> overlayTrackCounter;
	std::unique_ptr<CounterChartScan> counterScan;
	std::shared_ptr<CJCMCGChart> counterChart;
	std::string counterSourcePath;
	std::string counterSourceWarning;
	// Original note total spread over the stored notes of each track, rebuilt when the sequence
	// or the track weights change.
	std::vector<TrackNoteShare> overlayTrackShares{};
	const MIDISequence* overlayWeightsSequence = nullptr;
	uint64_t overlayWeightsSequenceID = 0;
	std::vector<MIDIPlayerConfig::TrackWeight> overlayWeightsConfig{};
	uint64_t plainPlayedNotes = 0;
	uint64_t plainNotesPerSecond = 0;
	uint64_t plainPolyphonyNotes = 0;
	std::atomic_bool loading = false;

	// A load asked for while the previous one is still stopping (right after Cancel)
	// starts once it has stopped, instead of being silently dropped.
	struct PendingLoad
	{
		bool waiting = false;
		std::string path;
		std::string entry;
	};
	PendingLoad pendingLoad;
	void StartPendingLoad();
	// Starts the detached load of the loader's MIDI. `splash` marks the built-in splash song.
	void StartLoadThread(std::unique_ptr<AbstractMIDILoader> newLoader, std::string pathStr,
		std::string entryStr, bool splash);

	LoadReport lastLoadReport;
	LoadReport pendingLoadReport;

#pragma region Stats
	double fps = 0.0;
	double audioBuffer = -1.0;
#pragma endregion

#pragma region Framebuffer for rendering
	std::unique_ptr<Framebuffer> renderFramebuffer;
	std::unique_ptr<Quad> fullscreenQuad;
#pragma endregion

	std::mutex appMutex;
	std::mutex thisMtx;
	std::mutex renderMtx;

	double lastRenderStartTimeMs = 0;
	double lastSavedTimeSecs = 0;
	double lastFrameTime = 0;
	RenderSettings currentRenderSettings;
	int currentFrame = 0;
	std::vector<uint8_t> exportPixels{};
	std::unique_ptr<FFmpegPipe> ffmpegPipe;

	// The loader is owned by the app rather than the loading thread: the loading dialog reads
	// its progress while the parse runs, so it has to outlive the thread that fills it. Once the
	// sequence is applied (or the load failed) it is dropped again together with the file bytes
	// it mapped, so a song does not keep its loader for the whole session.
	std::unique_ptr<AbstractMIDILoader> activeLoader;
	void ReleaseLoader();
	std::mutex loadErrorMutex;
	std::string pendingLoadError;

	// staging variables for thread-safe loading
	std::unique_ptr<MIDISequence> pendingSeq;
	std::unique_ptr<KeyNoteIndexData> pendingKeyIndex;
	std::string pendingTitle = "";
	std::atomic_bool hasPendingSeq{ false };

	// animated "Rendered with Comet" / "Now playing" card
	unsigned int introLogoTex = 0; // GL texture of assets/icons/icon512.png
	void LoadIntroLogo();
	void DrawIntroWatermark();
	double previewIntroStart = -1.0; // wall-clock secs when the current MIDI finished loading; <0 = not showing
	float introBlurY = 0.f;          // normalized, bottom-origin
	float introBlurH = 0.f;          // 0 = no blur this frame

	// prepares the app for rendering (disabling navigation, ui, etc.)
	void PrepareRendering();
	// finalizes rendering (re-enables navigation, etc.)
	void FinalizeRendering();
};