#pragma once

#include "../Config/MIDIPlayerConfig.h"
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
class TrackNoteCounter;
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
	RenderView* GetRenderView() { return renderView.get(); }
	std::shared_ptr<MIDITimer> GetTimer() { return timer; }
	Progress* GetProgress() { return prog; }
	ResourcePackList* GetPackList() { return packList.get(); }
	ColorPaletteList* GetColorList() { return colorList.get(); }
	NavigationBar* GetNavigationBar() { return navigationBar.get(); }
	std::string GetLastLoadedMIDIName() const { return pendingTitle; }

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
	};

	const LoadReport& GetLastLoadReport() const { return lastLoadReport; }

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

	// MOD: note farming (multiplier) support. The track counter measures the plain part of
	// each metric, the chart scan drives the counter when a .CJCMCG source is loaded, and the
	// graph overlay plots the same numbers the counter shows.
	void UpdateOverlayRates();
	std::unique_ptr<TrackNoteCounter> overlayTrackCounter;
	std::unique_ptr<CounterChartScan> counterScan;
	std::shared_ptr<CJCMCGChart> counterChart;
	std::string counterSourcePath;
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