#pragma once

#include "UI/MenuBuilder.h"
#include "WindowSystem.h"
#include "UI/NavigationBar.h"
#include "IO/ArchiveLoader.h"
#include "App/VideoRender/RenderSettings.h"

#include <atomic>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

class MIDIApp;
class UpdateChecker;
class Dialog;
class DiagnosisDialog;
class LoadingDialog;
class RenderVideoDialog;
class SettingsDialog;
class MessageDialog;
class ArchiveEntryDialog;
class LoadReportDialog;
class HelpDialog;
struct GLFWwindow;

struct WindowLaunchOptions
{
	std::string midi = "";

	// --render: each input is rendered in turn, to renderOutput (a video file, or a
	// folder when more than one input is given). --headless hides the window and the
	// process exits when the queue is done, so a batch can run unattended.
	std::vector<std::string> renderInputs{};
	std::string renderOutput = "";
	bool headless = false;
	int renderFPS = 0;
	int renderWidth = 0;
	int renderHeight = 0;
};

struct InputState
{
	// mouse
	int mouseButton = -1;
	bool mouseDown = false;
	bool mouseHold = false;
	bool mouseUp = false;

	// keyboard
	ImGuiKey key = ImGuiKey_None;
	bool ctrl = false;
	bool shift = false;
	bool alt = false;
	bool keyDown = false;
	bool keyHold = false;
	bool keyUp = false;
};

// No longer a window: it's the app shell that owns the WindowSystem, the main Window,
// the menu bar, and the dialogs. Public API is unchanged so MIDIApp doesn't care.
class MainWindow
{
public:
	MainWindow(const char* title);
	~MainWindow();
	void SetLaunchOptions(WindowLaunchOptions options) { this->options = std::move(options); }
	void Run();
	bool CanShowNavigationBar();
	bool IsFullscreen() { return mainWindow && mainWindow->IsFullscreen(); }
	void ToggleFullscreen();
	void SetTitleInfo(std::string midiName = "");
	GLFWwindow* GetInternalWindow() { return mainWindow ? mainWindow->Handle() : nullptr; }

	void OpenMIDIDialog();
	void LoadMIDIFile(const std::string& path);
	void LoadMIDIFile(const std::string& path, const std::string& archiveEntry);
	// Reloads the file that is loaded (File > Reload); the same happens by itself when
	// that file changes on disk.
	void ReloadMIDIFile();

	bool IsGLReady() const { return isGLReady; }
	int GetGLMajor() const { return windowSystem.GetGLMajor(); }
	int GetGLMinor() const { return windowSystem.GetGLMinor(); }
	bool HasGLVersion(int major, int minor) const { return windowSystem.HasGLVersion(major, minor); }

private:
	// An archive's MIDI list is read on a worker thread, so a big archive no longer
	// freezes the window while it is being opened.
	struct LoadScan
	{
		std::vector<ArchiveLoader::EntryInfo> entries;
		std::string error;
		std::atomic<bool> done{ false };
	};

	struct RenderJob
	{
		std::string input;
		std::string entry;
		std::string output;
	};

	void StartLoad(const std::string& path, const std::string& entry);
	void StartEntryScan(const std::string& path);
	void PollEntryScan();
	void CheckForFileChanges();
	void AddRecentFile(const std::string& path);
	void PrepareBatchRender();
	void StartNextBatchJob();
	void UpdateBatchRender();

	void InitializeAppResources(); // after GL is up
	void BuildMenuBar();
	void InitializeDialogs();
	void InitializeTheme();
	void LoadWindowIcon();
	void PostInit();
	void DetectInput();
	void RenderUI();

	// ---- member order matters: destroyed bottom-to-top ----
	// windowSystem first => destroyed LAST, so MIDIApp's GL resources are freed while the
	// context is still alive (before, glfwTerminate ran in ~MainWindow's body, i.e. before midiApp died)
	WindowSystem windowSystem;
	Window* mainWindow = nullptr;

	std::unique_ptr<MIDIApp> midiApp;
	std::unique_ptr<UpdateChecker> updateChecker;
	WindowLaunchOptions options{};
	MenuBuilder menuBuilder;

	std::string title = "Window";
	std::string titleInfo = "No MIDI Loaded";
	bool isGLReady = false;

	// loading/hot reload state
	std::shared_ptr<LoadScan> loadScan;
	std::string loadScanPath;
	std::string queuedLoadPath;
	std::string lastLoadPath;
	std::string lastLoadEntry;
	std::filesystem::file_time_type lastLoadWriteTime{};
	bool hasLastLoadWriteTime = false;
	double nextLoadFileCheck = 0.0;
	// Path of the last load that was added to File > Open recent.
	std::string lastReportedLoadPath;

	// batch render state (--render)
	bool isBatchRunning = false;
	bool batchWaitingForLoad = false;
	size_t batchJobIndex = 0;
	std::vector<RenderJob> batchJobs{};
	RenderSettings batchRenderSettings{};

	// dialogs: plain members, no registry / dynamic_cast lookup
	std::unique_ptr<DiagnosisDialog> diagnosisDialog;
	std::unique_ptr<LoadingDialog> loadingDialog;
	std::unique_ptr<RenderVideoDialog> renderVideoDialog;
	std::unique_ptr<SettingsDialog> settingsDialog;
	std::unique_ptr<MessageDialog> messageDialog;
	std::unique_ptr<ArchiveEntryDialog> archiveEntryDialog;
	std::unique_ptr<LoadReportDialog> loadReportDialog;
	std::unique_ptr<HelpDialog> helpDialog;
};