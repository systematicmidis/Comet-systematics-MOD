#pragma once

#include "../Config/MIDIPlayerConfig.h"
#include "../Render/NoteCounter/CounterChartScan.h"
#include "VideoRender/RenderSettings.h"

#include <array>
#include <memory>
#include <functional>
#include <mutex>
#include <atomic>
#include <string>
#include <vector>
#include <cstdint>
#include <type_traits>
#include <utility>

class MainWindow;
class ThemesList;
class FontList;
class AbstractMIDIRenderer;
class AbstractOverlayRenderer;
class NavigationBar;
class NoteCounterInfo;
class NoteCounterRenderer;
class ScoreOverlay;
class TrackNoteCounter;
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

// Matches Dear ImGui's `enum ImGuiKey : int { ... };` declaration exactly
// (name, underlying type, non-class enum) so we can use it here without
// pulling in the rest of imgui.h.
enum ImGuiKey : int;

struct InputState;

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

	// Runs a renderer switch that was requested from a dialog's GLFW/ImGui context.
	void ApplyPendingRenderer();
	std::function<void()> deferredRendererSwitch;

	bool IsGLReady() const;
	void LoadResources();
	void LoadColorPalettes();
	void LoadMIDI(const char* path, std::string archiveEntry = {});
	void UnloadMIDI();
	void UpdatePendingSequence();
	void RenderMIDIVideo(const RenderSettings& renderSettings);
	void RegisterInput(InputState& inputState);

	Localization* GetLocalization() { return localization.get(); }
	void SetLanguage(const std::string& id);
	// True once after a language change, so the menu bar and window title can be rebuilt.
	[[nodiscard]] bool WasLocalizationDirty()
	{
		return std::exchange(localizationDirty, false);
	}

	// Pushes everything a crash report should know about the current session (crash-report
	// settings, a snapshot of the config, loaded MIDI details) into the crash reporter. Call it
	// whenever any of that changes rather than per frame.
	void UpdateCrashContext();

	// Collects the runtime-owned settings (audio, the active renderer's options) into the config and
	// writes config.yml. Called when the user applies settings and again on exit, so nothing is lost
	// if the app is killed rather than closed.
	void SaveSettings();

	MIDISequence* GetRendererSequence();

	// The note counter and graph count this chart instead of the rendered MIDI when one is loaded.
	// Returns null when the counter simply follows the MIDI.
	const CJCMCGChart* GetCounterChart() const { return counterChart.get(); }
	const std::string& GetCounterSourcePath() const { return counterSourcePath; }
	// Display name of the MIDI loaded last (empty when none).
	const std::string& GetLoadedMIDIPath() const { return pendingPath; }
	// Song name for the intro card: the entry selected inside an archive when there was one,
	// otherwise the loaded file name. Keeping it separate from pendingTitle leaves the window title
	// showing the archive file that was opened.
	const std::string& GetLoadedMIDITitle() const { return pendingArchiveEntry.empty() ? pendingTitle : pendingArchiveEntry; }
	// Loads a .CJCMCG chart as the counter/graph source. Returns false and logs on failure.
	bool LoadCounterSource(const char* path);
	void ClearCounterSource();
	MIDIAudio* GetMIDIAudio() { return midiAudio.get(); }
	ThemesList* GetThemeList() { return themesList.get(); }
	FontList* GetFontList() { return fontList.get(); }
	NoteCounterInfo* GetNoteCounterInfo() { return noteCounterInfo.get(); }

	// Per-track plain split for the overlay rates, all measured in one place. The note counter and
	// the Graph overlay both read these, so their numbers come from a single computation and cannot
	// disagree - including the first moment after a MIDI loads or the playhead is seeked.
	uint64_t GetPlainPlayedNotes() const { return plainPlayedNotes; }
	uint64_t GetPlainNotesPerSecond() const { return plainNotesPerSecond; }
	uint64_t GetPlainPolyphony() const { return plainPolyphony; }
	MIDIPlayerConfig* GetConfig() { return &config; }
	MainWindow* GetMainWindow() { return mainWindow; }
	RenderView* GetRenderView() { return renderView.get(); }
	std::shared_ptr<MIDITimer> GetTimer() { return timer; }
	std::shared_ptr<Progress> GetProgress() { return prog; }
	ResourcePackList* GetPackList() { return packList.get(); }
	ColorPaletteList* GetColorList() { return colorList.get(); }
	NavigationBar* GetNavigationBar() { return navigationBar.get(); }

	const RenderSettings& GetCurrentRenderSettings() const { return currentRenderSettings; }
	// Lead-in used by the interactive playhead. Synthesia needs the same 5.4 s pre-roll as its
	// video export so the intro card is gone before the first falling note reaches the keys.
	double GetPreviewPrerollSeconds();
	double GetPreviewStartTime();
	// Index of the render frame currently being drawn. Card timing is derived from it so the
	// exported frames and the card cannot drift apart.
	int GetCurrentFrame() const { return currentFrame; }
	
	const double GetFPS() const
	{
		return fps;
	}
	const double GetAudioBufferSeconds() const
	{
		return audioBuffer;
	}

	// 95th percentile of the last N preview frame times, in milliseconds. Zero until enough
	// frames have been measured.
	double GetFrameTimeP95Ms() const;

	bool IsLoading() const { return loading.load(); }
	bool IsProcessingVisuals() const;
	// True while a file is being opened, so the loading window (not the renderer-switch
	// overlay) owns the indication.
	bool IsFileVisualProcessing() const;
	float GetVisualProcessingProgress() const;

	// A load that failed leaves its reason here so the window can show it once, instead of the
	// reason only reaching the console and the loading dialog simply vanishing.
	bool ConsumeLoadError(std::string& message);
	void SetLoadError(const std::string& message);
	bool IsRendering() const { return rendering.load(); }

	void BuildFontAtlas();

	void Update();
	void UpdateNoteCounterInfo();
	void RunFrame();
	void CaptureFrame();
	void OnResize(int width, int height);

	// Body lives in MIDIApp.cpp: constructs MIDILoader/MultithreadedMIDILoader
	// via make_shared, which needs their complete types.
	std::shared_ptr<AbstractMIDILoader> CreateLoader(const char* path, const std::string& archiveEntry = {});

	bool hasSequence = false;
	std::atomic_bool rendering = false;
	double seqLength = 0.0;

	// animated "Rendered with Comet Systematics MOD" / "Now playing" card
	unsigned int introLogoTex = 0; // GL texture of assets/icons/icon512.png
	unsigned int introArtTex = 0;  // optional config.introCard.artworkPath image
	std::string introArtPath;
	void LoadIntroLogo();
	void LoadIntroArtwork();
	void DrawIntroWatermark();
	double previewIntroStart = -1.0; // wall-clock secs when the current MIDI finished loading; <0 = not showing
	float introBlurY = 0.f;          // normalized, bottom-origin
	float introBlurH = 0.f;          // 0 = no blur this frame

private:
	MainWindow* mainWindow;
	MIDIPlayerConfig config;

	std::unique_ptr<Localization> localization;
	bool localizationDirty = false;

	std::unique_ptr<ThemesList> themesList;
	std::unique_ptr<FontList> fontList;
	std::unique_ptr<AbstractMIDIRenderer> renderer;
	// A renderer that needs the merged per-key store is built immediately but installed only
	// after the worker has finished converting a packed sequence. The old renderer keeps drawing
	// in the meantime, so selecting Piano From Above on a huge file no longer freezes the window.
	std::unique_ptr<AbstractMIDIRenderer> pendingRenderer;
	std::shared_ptr<MIDISequence> pendingRendererSequence;
	// The renderer only keeps a raw sequence pointer, so the app owns the loaded sequence.
	std::shared_ptr<MIDISequence> loadedSequence;
	std::vector<std::unique_ptr<AbstractOverlayRenderer>> overlays;
	std::unique_ptr<ScoreOverlay> scoreOverlay;
	std::unique_ptr<NavigationBar> navigationBar;
	std::shared_ptr<NoteCounterInfo> noteCounterInfo;
	// Owns the per-track cursors behind GetPlain*(); updated once per frame by UpdateOverlayRates().
	std::unique_ptr<TrackNoteCounter> overlayTrackCounter;
	uint64_t plainPlayedNotes = 0;
	uint64_t plainNotesPerSecond = 0;
	uint64_t plainPolyphony = 0;

	// Optional .CJCMCG chart the counter/graph read instead of the rendered MIDI.
	std::shared_ptr<CJCMCGChart> counterChart;
	std::string counterSourcePath = "";
	CounterChartScan counterScan;

	// Fills the GetPlain*() values from the loaded sequence and the current playhead. Called once
	// per frame before the overlays draw, so every overlay sees the same split.
	void UpdateOverlayRates();
	std::unique_ptr<BlurredQuadRenderer> blurredQuadRenderer; // for everything including note counter background, etc.
	std::unique_ptr<ResourcePackList> packList;
	std::shared_ptr<ColorPaletteList> colorList;
	std::shared_ptr<RenderView> renderView;
	std::shared_ptr<Progress> prog;
	std::shared_ptr<MIDITimer> timer;
	std::unique_ptr<MIDIAudio> midiAudio;
	std::atomic_bool loading = false;

	std::mutex loadErrorMutex;
	std::string loadError = "";
	bool hasLoadError = false;
	
#pragma region Stats
	double fps = 0.0;
	std::array<float, 240> frameTimes{};
	size_t frameTimeCount = 0;
	size_t frameTimeNext = 0;
	void TrackFrameTime(float dt);
	double audioBuffer = -1.0;
#pragma endregion

#pragma region Framebuffer for rendering
	std::unique_ptr<Framebuffer> renderFramebuffer;
	std::unique_ptr<Quad> fullscreenQuad;
#pragma endregion

	// Synthesia renders use the reference's note-fall lead-in, which temporarily overrides the
	// preview's note-size window. The original value is restored when the render finishes.
	long savedViewTicks = 0;
	bool hasSavedViewTicks = false;
	void ApplySynthesiaRenderView();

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
	std::shared_ptr<MIDISequence> pendingSeq = nullptr;
	std::string pendingTitle = "";
	// Entry chosen inside an archive, if the last load came from one. Used by the intro card so
	// it shows the song's name rather than the archive's file name.
	std::string pendingArchiveEntry = "";
	// Full path of the MIDI currently being loaded, kept for crash reports.
	std::string pendingPath = "";
	std::string currentMidiPath = "";
	std::atomic_bool hasPendingSeq{ false };

	// Cheap per-frame half of UpdateCrashContext: just the flags that change as playback runs.
	void UpdateCrashRuntimeFlags();
	void FinishPendingRenderer();
	// Builds the selected renderer for a packed sequence without blocking: the per-key store is
	// prepared on a worker and installed by FinishPendingRenderer. Unlike a renderer switch this
	// keeps the user's renderer instead of forcing MIDITrail.
	void DeferPendingSequenceRenderer(std::shared_ptr<MIDISequence> sequence);
	bool pendingRendererStartsPlayback = false;
	// Per-file presets are applied on the render thread after the sequence is safely staged.
	void ApplyFilePreset(const std::string& path);
	void SaveFilePreset(const std::string& path);

	// prepares the app for rendering (disabling navigation, ui, etc.)
	void PrepareRendering();
	// finalizes rendering (re-enables navigation, etc.)
	void FinalizeRendering();
};