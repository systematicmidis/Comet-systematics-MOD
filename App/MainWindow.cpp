#include "MainWindow.h"
#include "MIDIApp.h"
#include "Diagnosis/DiagnosisDialog.h"
#include "Dialog/LoadingDialog.h"
#include "Dialog/RenderVideoDialog.h"
#include "Dialog/SettingsDialog.h"
#include "Dialog/MessageDialog.h"
#include "Dialog/ArchiveEntryDialog.h"
#include "Dialog/LoadReportDialog.h"
#include "Dialog/HelpDialog.h"
#include "Utils.h"
#include <filesystem>
#include "IO/ArchiveLoader.h"
#include "imgui.h"
#include "Render/Renderer/PrimitiveShaders.h"
#include "Fonts.h"
#include <iostream>
#include <thread>
#include <chrono>
#include "nfd.h"
#include "Comet.h"
#include "UI/Themes/Themes.h"
#include "Config/MIDIPlayerConfig.h"
#include "UpdateChecker.h"
#include "App/Localization/Localization.h"
#include <algorithm>
#include <format>

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include "stb_image.h"

#include "icon32.hpp"

#include "Debug/Logger.h"

namespace
{
	// REFACTOR: one caller per translation unit, matching the WindowSystem/Localization convention.
	static inline Logger::LogCaller logger = Logger::GetCaller("MainWindow");

	std::string Utf8PathPart(const std::string& path, bool parent)
	{
		const std::filesystem::path fsPath = Utils::PathFromUtf8(path);
		const auto u8 = (parent ? fsPath.parent_path().filename() : fsPath.filename()).u8string();
		return std::string(u8.begin(), u8.end());
	}

	// A recent file shows its file name; when two entries share a name, the parent folder is added
	// so they can be told apart.
	std::string RecentFileLabel(const std::vector<std::string>& recent, size_t index)
	{
		std::string label = Utf8PathPart(recent[index], false);
		if (label.empty())
			label = recent[index];

		const bool duplicate = std::any_of(recent.begin(), recent.end(),
			[&recent, index, &label](const std::string& other)
			{
				return &other != &recent[index] && Utf8PathPart(other, false) == label;
			});
		if (duplicate)
		{
			const std::string parent = Utf8PathPart(recent[index], true);
			if (!parent.empty())
				label += " (" + parent + ")";
		}
		return label;
	}
}

MainWindow::MainWindow(const char* title)
{
	this->title = std::string(title);
	// REFACTOR: one Debug line per construction step so a hung/failed startup can be localised.
	logger.Debug("MainWindow init: update checker");
	updateChecker = std::make_unique<UpdateChecker>();
	logger.Debug("MainWindow init: MIDIApp");
	midiApp = std::make_unique<MIDIApp>(this);

	// glfw + GL + glad + ImGui context + backends all happen inside OpenWindow
	MIDIPlayerConfig* cfg = midiApp->GetConfig();
	WindowState state;
	state.title = this->title;
	state.width = cfg->render.GetWidth();
	state.height = cfg->render.GetHeight();
	state.rootPanel = false; // the renderer owns the main framebuffer

	logger.Debug("MainWindow init: opening the main window (GLFW + GL + glad + ImGui)");
	mainWindow = windowSystem.OpenWindow(std::move(state));
	if (!mainWindow)
	{
		// REFACTOR: was an stderr print; routed through the logger like every other startup failure.
		logger.Error("Failed to create the main window - startup aborted");
		return;
	}
	mainWindow->SetOnResize([this](int w, int h) { midiApp->OnResize(w, h); });
	mainWindow->SetOnDrop([this](const std::vector<std::string>& files) {
		// Dropping a song on the window opens it, exactly like File > Open. A drop while a
		// video is rendering is ignored so it can't replace the song being rendered.
		if (files.empty() || !midiApp || midiApp->IsRendering()) return;
		LoadMIDIFile(files.front());
		});

	// these need a current ImGui context, which now exists
	logger.Debug("MainWindow init: themes");
	CometDefaultThemes::InitializeDefaultThemes();
	InitializeTheme();
	logger.Debug("MainWindow init: font atlas");
	midiApp->BuildFontAtlas(); // builds into the shared atlas (main context is current)

	logger.Debug("MainWindow init: dialogs");
	InitializeDialogs();
	logger.Debug("MainWindow init: menu bar");
	BuildMenuBar();
	logger.Debug("MainWindow init: app resources");
	InitializeAppResources();

#ifdef COMET_DEBUG
	// REFACTOR: replaces a raw stdout print; Debug verbosity is now controlled by Logger::Threshold().
	logger.Debug("GL version: {}", reinterpret_cast<const char*>(glGetString(GL_VERSION)));
#endif

	PostInit();
}

MainWindow::~MainWindow()
{
	if (mainWindow)
	{
		mainWindow->SetOnResize(nullptr);
		mainWindow->SetOnDrop(nullptr);
		mainWindow->MakeCurrent(); // midiApp's GL objects are freed right after this body
	}
}

void MainWindow::InitializeDialogs()
{
	diagnosisDialog = std::make_unique<DiagnosisDialog>(midiApp.get());
	loadingDialog = std::make_unique<LoadingDialog>(midiApp.get());
	renderVideoDialog = std::make_unique<RenderVideoDialog>(midiApp.get());
	settingsDialog = std::make_unique<SettingsDialog>(midiApp.get());
	messageDialog = std::make_unique<MessageDialog>(midiApp->GetLocalization());
	archiveEntryDialog = std::make_unique<ArchiveEntryDialog>(this, midiApp->GetLocalization());
	loadReportDialog = std::make_unique<LoadReportDialog>(midiApp.get());
	helpDialog = std::make_unique<HelpDialog>(midiApp.get());

	for (Dialog* d : std::initializer_list<Dialog*>{
		diagnosisDialog.get(), loadingDialog.get(), renderVideoDialog.get(),
		settingsDialog.get(), messageDialog.get(), archiveEntryDialog.get(),
		loadReportDialog.get(), helpDialog.get() })
	{
		d->Attach(&windowSystem, mainWindow);
	}
}

void MainWindow::OpenMIDIDialog()
{
	std::string outPath;
	// Archives and compressed MIDIs are accepted too; the loader picks the MIDI inside them.
	Utils::ChooseFile(outPath, "mid,mid31,midi,kar,7z,001,zip,xz,lzma,gz,bz2,bzip2,zst,zstd,lz4,rar,r00,tar,tgz,tbz,tbz2,txz,cab");
	if (outPath.empty()) return;
	LoadMIDIFile(outPath);
}

void MainWindow::LoadMIDIFile(const std::string& path)
{
	LoadMIDIFile(path, std::string());
}

void MainWindow::LoadMIDIFile(const std::string& path, const std::string& archiveEntry)
{
	if (path.empty() || !midiApp) return;

	// The song's entry has to be known before loading starts. A container with several named
	// songs asks which one, instead of loading whichever happened to be largest.
	if (!archiveEntry.empty())
	{
		StartLoad(path, archiveEntry);
		return;
	}

	if (loadScan)
	{
		// The previous archive is still being listed. Reading another archive at the same
		// time would make both slower, so this request runs when that one is done.
		queuedLoadPath = path;
		return;
	}

	if (!ArchiveLoader::IsArchive(Utils::PathFromUtf8(path)))
	{
		StartLoad(path, std::string());
		return;
	}

	StartEntryScan(path);
}

void MainWindow::StartLoad(const std::string& path, const std::string& entry)
{
	this->midiApp->LoadMIDI(path.c_str(), entry);

	// A file edited elsewhere is loaded again when it changes, so the next save doesn't need
	// Comet to be restarted.
	lastLoadPath = path;
	lastLoadEntry = entry;

	std::error_code ec;
	const auto writeTime = std::filesystem::last_write_time(Utils::PathFromUtf8(path), ec);
	hasLastLoadWriteTime = !ec;
	lastLoadWriteTime = writeTime;

	// A batch render doesn't want its dialog to pop up for every file.
	if (loadingDialog && !isBatchRunning)
		loadingDialog->Open();
}

void MainWindow::StartEntryScan(const std::string& path)
{
	auto scan = std::make_shared<LoadScan>();
	loadScan = scan;
	loadScanPath = path;

	// Listing a big archive can take seconds, and it used to freeze the window while it ran.
	// The worker fills the list while the UI keeps drawing, and PollEntryScan continues.
	std::thread([scan, path]() {
		scan->entries = ArchiveLoader::ListMidiEntries(Utils::PathFromUtf8(path), &scan->error);
		scan->done.store(true);
	}).detach();

	const auto scanNameU8 = Utils::PathFromUtf8(path).filename().u8string();
	SetTitleInfo("Scanning " + std::string(scanNameU8.begin(), scanNameU8.end()) + "...");
}

void MainWindow::PollEntryScan()
{
	if (!loadScan || !loadScan->done.load())
		return;

	auto scan = loadScan;
	loadScan = nullptr;

	const std::string path = loadScanPath;
	loadScanPath.clear();

	if (!scan->error.empty() && scan->entries.empty())
		std::cerr << "Could not list the MIDIs in the archive: " << scan->error << std::endl;

	if (scan->entries.size() > 1 && archiveEntryDialog)
	{
		SetTitleInfo(midiApp->GetLastLoadedMIDIName());
		archiveEntryDialog->Open(path, std::move(scan->entries));
	}
	else if (scan->entries.size() == 1)
	{
		StartLoad(path, scan->entries.front().name);
	}
	else
	{
		StartLoad(path, std::string());
	}

	// A load asked for while this list was being read runs now, with its own scan.
	if (!queuedLoadPath.empty())
	{
		const std::string queued = std::move(queuedLoadPath);
		queuedLoadPath.clear();
		LoadMIDIFile(queued);
	}
}

void MainWindow::ReloadMIDIFile()
{
	// Reloading while a load or a render is already running would fight that work.
	if (lastLoadPath.empty() || midiApp->IsLoading() || midiApp->IsRendering())
		return;

	std::cout << "Reloading " << lastLoadPath << std::endl;
	LoadMIDIFile(lastLoadPath, lastLoadEntry);
}

void MainWindow::CheckForFileChanges()
{
	// Hot reload: a file saved from an editor is loaded again, so the window keeps showing
	// what the file says without Comet being restarted.
	if (!hasLastLoadWriteTime || lastLoadPath.empty()) return;
	if (isBatchRunning || loadScan) return;
	if (midiApp->IsLoading() || midiApp->IsRendering()) return;

	const double now = Utils::GetCurrTime<std::chrono::milliseconds>() / 1000.0;
	if (now < nextLoadFileCheck) return;
	nextLoadFileCheck = now + 0.5;

	std::error_code ec;
	const auto writeTime = std::filesystem::last_write_time(Utils::PathFromUtf8(lastLoadPath), ec);
	if (ec)
	{
		hasLastLoadWriteTime = false;
		return;
	}

	if (writeTime == lastLoadWriteTime)
		return;

	std::cout << "The loaded file changed on disk; reloading it." << std::endl;
	LoadMIDIFile(lastLoadPath, lastLoadEntry);
}

void MainWindow::PrepareBatchRender()
{
	batchRenderSettings = RenderSettings{};
	if (options.renderWidth > 0) batchRenderSettings.width = options.renderWidth;
	if (options.renderHeight > 0) batchRenderSettings.height = options.renderHeight;
	if (options.renderFPS > 0) batchRenderSettings.fps = options.renderFPS;

	const bool singleFile = options.renderInputs.size() == 1 &&
		Utils::PathFromUtf8(options.renderOutput).has_extension();
	const std::filesystem::path output = Utils::PathFromUtf8(options.renderOutput);

	if (!singleFile)
	{
		std::error_code ec;
		std::filesystem::create_directories(output, ec);
		if (ec)
		{
			std::cerr << "Could not create the output folder " << options.renderOutput << " ("
				<< ec.message() << ")." << std::endl;
			mainWindow->Close();
			return;
		}
	}

	for (const std::string& input : options.renderInputs)
	{
		RenderJob job;
		job.input = input;
		if (singleFile)
			job.output = options.renderOutput;
		else
		{
			const auto stemU8 = Utils::PathFromUtf8(input).stem().u8string();
			const std::string stem(stemU8.begin(), stemU8.end());
			const auto outputU8 = (output / Utils::PathFromUtf8(stem + ".mp4")).u8string();
			job.output = std::string(outputU8.begin(), outputU8.end());
		}
		batchJobs.push_back(std::move(job));
	}

	if (batchJobs.empty())
	{
		mainWindow->Close();
		return;
	}

	// The window only gives the renderer a GL context; hiding it lets a batch run without
	// taking over the desktop.
	if (options.headless)
		glfwHideWindow(mainWindow->Handle());

	isBatchRunning = true;
	batchJobIndex = 0;

	std::cout << "Rendering " << batchJobs.size() << " MIDI file(s)." << std::endl;
	StartNextBatchJob();
}

void MainWindow::StartNextBatchJob()
{
	if (batchJobIndex >= batchJobs.size())
	{
		std::cout << "Rendered " << batchJobs.size() << " MIDI file(s)." << std::endl;
		isBatchRunning = false;
		mainWindow->Close();
		return;
	}

	const RenderJob& job = batchJobs[batchJobIndex];
	std::cout << "[" << (batchJobIndex + 1) << "/" << batchJobs.size() << "] " << job.input << std::endl;

	batchWaitingForLoad = true;
	StartLoad(job.input, job.entry);
}

void MainWindow::UpdateBatchRender()
{
	if (!isBatchRunning) return;

	if (batchWaitingForLoad)
	{
		if (midiApp->IsLoading() || loadScan) return;

		// A load that just finished is applied here, so this check sees its sequence
		// instead of waiting for the next frame.
		midiApp->UpdatePendingSequence();

		if (!midiApp->hasSequence)
		{
			std::cerr << "Skipping " << batchJobs[batchJobIndex].input
				<< ": it could not be loaded.";
			const std::string loadError = midiApp->TakeLoadError();
			if (!loadError.empty()) std::cerr << ' ' << loadError;
			std::cerr << std::endl;
			batchWaitingForLoad = false;
			batchJobIndex++;
			StartNextBatchJob();
			return;
		}

		batchWaitingForLoad = false;

		RenderSettings settings = batchRenderSettings;
		settings.outputPath = batchJobs[batchJobIndex].output;

		const auto extensionU8 = settings.outputPath.extension().u8string();
		const std::string extension(extensionU8.begin(), extensionU8.end());
		if (Utils::EqualsIgnoreCase(extension, ".mov"))
			settings.outputFormat = RenderOutputFormat::MOV;
		else if (Utils::EqualsIgnoreCase(extension, ".avi"))
			settings.outputFormat = RenderOutputFormat::AVI;
		else
			settings.outputFormat = RenderOutputFormat::MP4;

		std::cout << "Rendering to " << settings.outputPath << std::endl;
		midiApp->RenderMIDIVideo(settings);
		return;
	}

	if (midiApp->IsRendering()) return;

	// The render finished; the next file starts on the next frame.
	batchJobIndex++;
	StartNextBatchJob();
}

void MainWindow::BuildMenuBar()
{
	menuBuilder = MenuBuilder();

	Localization* localization = midiApp->GetLocalization();

	SubMenu& fileMenu = menuBuilder.CreateMenu(TRANSLATE("menu.file"));
	fileMenu.AddItem(new MenuButton(TRANSLATE("menu.file.open"), [this]() {
		this->OpenMIDIDialog();
		}));

	SubMenu* recentMenu = new SubMenu(TRANSLATE("menu.file.recent"));
	fileMenu.AddItem(recentMenu);
	{
		const std::vector<std::string>& recentFiles = midiApp->GetConfig()->app.recentFiles;
		if (recentFiles.empty())
		{
			recentMenu->AddItem(new MenuButton(TRANSLATE("menu.file.recent.empty"), []() {}, false));
		}
		else
		{
			for (size_t i = 0; i < recentFiles.size(); ++i)
			{
				const std::string path = recentFiles[i];
				recentMenu->AddItem(new MenuButton(RecentFileLabel(recentFiles, i), [this, path]() {
					this->LoadMIDIFile(path);
					}));
			}
			recentMenu->AddItem(new MenuSeparator());
			recentMenu->AddItem(new MenuButton(TRANSLATE("menu.file.recent.clear"), [this]() {
				midiApp->GetConfig()->app.recentFiles.clear();
				midiApp->SaveSettings();
				BuildMenuBar();
				}));
		}
	}

	fileMenu.AddItem(new MenuButton(TRANSLATE("menu.file.reload"), [this]() {
		this->ReloadMIDIFile();
		}));
	fileMenu.AddItem(new MenuButton(TRANSLATE("dialog.load_report.title"), [this]() {
		if (this->loadReportDialog) this->loadReportDialog->Open();
		}));
	fileMenu.AddItem(new MenuButton(TRANSLATE("menu.file.render"), [this]() {
		this->renderVideoDialog->Open();
		}));
	fileMenu.AddItem(new MenuButton(TRANSLATE("menu.file.diagnose"), [this]() {
		this->diagnosisDialog->Open();
		}));
	fileMenu.AddItem(new MenuButton(TRANSLATE("menu.file.screenshot"), [this]() {
		std::cout << "Will be implemented soon" << std::endl;
		}));
	fileMenu.AddItem(new MenuButton(TRANSLATE("menu.file.quit"), [this]() { mainWindow->Close(); }));

	SubMenu& playMenu = menuBuilder.CreateMenu(TRANSLATE("menu.play"));
	playMenu.AddItem(new MenuButton(TRANSLATE("menu.play.stop"), [this]() {
		auto timer = midiApp->GetTimer();
		timer->Stop();
		}));
	playMenu.AddItem(new MenuButton(TRANSLATE("menu.play.unload"), [this]() {
		auto timer = midiApp->GetTimer();
		timer->Stop();
		midiApp->UnloadMIDI();
		}));

	SubMenu& viewMenu = menuBuilder.CreateMenu(TRANSLATE("menu.view"));
	viewMenu.AddItem(new MenuCheckbox(TRANSLATE("menu.view.counter"), &(midiApp->GetConfig()->render.showCounter)));

	SubMenu& optionMenu = menuBuilder.CreateMenu(TRANSLATE("menu.options"));
	optionMenu.AddItem(new MenuButton(TRANSLATE("menu.options.settings"), [this]() {
		this->settingsDialog->Open();
		}));
	SubMenu& helpMenu = menuBuilder.CreateMenu(TRANSLATE("menu.help"));
	helpMenu.AddItem(new MenuButton(TRANSLATE("menu.help.help"), [this]() {
		if (this->helpDialog) this->helpDialog->Open();
		}));
	helpMenu.AddItem(new MenuButton(TRANSLATE("menu.help.whatsnew"), [this]() {
		if (this->helpDialog) this->helpDialog->OpenPage("whatsnew");
		}));
	helpMenu.AddItem(new MenuButton(TRANSLATE("menu.help.kofi"), [this]() {
		Utils::OpenURL("https://ko-fi.com/ponluxime");
		}));
	helpMenu.AddItem(new MenuButton(TRANSLATE("menu.help.discord"), []() {
		Utils::OpenURL("https://discord.gg/3QGMZuNpTf");
		}));
	helpMenu.AddItem(new MenuButton(TRANSLATE("menu.help.update"), [this, localization]() {
		if (!this->updateChecker || !this->messageDialog) return;

		auto result = this->updateChecker->CheckForUpdate();

		switch (result.status)
		{
			case UpdateChecker::UPDATE_AVAILABLE:
			{
				std::string msg = TRANSLATE("dialog.update.available.content");
				const std::string version = result.retrievedVersion.ToString();
				const std::size_t placeholder = msg.find("{}");
				if (placeholder != std::string::npos)
					msg.replace(placeholder, 2, version);
				else
					msg += " (" + version + ")";

				this->messageDialog->Open("dialog.update.available.title", msg,
					MessageDialog::ButtonType::YesNo, [result](MessageDialog::Result res)
					{
						if (res == MessageDialog::Result::Yes)
							Utils::OpenURL(result.githubUrl);
					});
				break;
			}
			case UpdateChecker::UP_TO_DATE:
			{
				this->messageDialog->Open("dialog.update.synced.title",
					TRANSLATE("dialog.update.synced.content"), MessageDialog::ButtonType::OK);
				break;
			}
			case UpdateChecker::CHECK_ERROR:
			{
				this->messageDialog->Open("dialog.update.error.title",
					TRANSLATE("dialog.update.error.content"), MessageDialog::ButtonType::OK);
				break;
			}
		}
		}));
}

void MainWindow::InitializeAppResources()
{
#ifdef COMET_DEBUG
	// REFACTOR: Debug-level logging replaces the raw stdout behind COMET_DEBUG; verbosity is now
	// controlled at runtime by Logger::Threshold() instead of a compile flag.
	logger.Debug("Loading app resources");
#endif
	LoadWindowIcon();
	InitPrimitiveShaders();
	midiApp->LoadResources();

	// The theme is loaded with the app resources, so apply its title-bar style to the
	// main window and every dialog that has already been created.
	if (ThemesList* themes = midiApp->GetThemeList())
	{
		if (AppTheme* theme = themes->GetCurrentTheme())
			windowSystem.SetDarkTitleBars(theme->darkTitleBar);
	}
#ifdef COMET_DEBUG
	logger.Debug("App resources loaded");
#endif
}

void MainWindow::LoadWindowIcon()
{
	int w = 0, h = 0;
	unsigned char* pixels = stbi_load_from_memory(
		icon32_png_data,
		static_cast<int>(icon32_png_size),
		&w, &h, nullptr, 4);

	if (pixels)
	{
		windowSystem.SetDefaultIcon(w, h, pixels); // applies to the main window and every dialog window
		stbi_image_free(pixels);
	}
	else
	{
		// REFACTOR: a corrupt/empty embedded PNG used to be ignored silently. Non-fatal: Warn only.
		logger.Warn("Failed to decode the embedded window icon ({} bytes) - continuing without an icon",
			icon32_png_size);
	}
}

void MainWindow::PostInit()
{
	mainWindow->SetVSync(midiApp->GetConfig()->render.GetVSync());
	SetTitleInfo();
	isGLReady = true;
}

void MainWindow::SetTitleInfo(std::string midiName)
{
	Localization* localization = midiApp->GetLocalization();
	titleInfo = midiName.empty() ? TRANSLATE("title.nomidi") : midiName;
	mainWindow->SetTitle(title + " | " + titleInfo);
}

void MainWindow::AddRecentFile(const std::string& path)
{
	if (path.empty() || !midiApp) return;

	std::vector<std::string>& recent = midiApp->GetConfig()->app.recentFiles;
	const auto it = std::find_if(recent.begin(), recent.end(),
		[&path](const std::string& entry) { return Utils::EqualsIgnoreCase(entry, path); });
	if (it == recent.begin()) return; // already the newest entry

	if (it != recent.end()) recent.erase(it);
	recent.insert(recent.begin(), path);
	if (recent.size() > MIDIPlayerConfig::ConfigApp::MAX_RECENT_FILES)
		recent.resize(MIDIPlayerConfig::ConfigApp::MAX_RECENT_FILES);

	midiApp->SaveSettings();
	BuildMenuBar();
}

void MainWindow::Run()
{
	// launch options
	if (!options.renderInputs.empty())
	{
		PrepareBatchRender();
	}
	else if (!options.midi.empty())
	{
		LoadMIDIFile(options.midi);
	}
	else if (midiApp->GetConfig()->midi.showSplashMidi)
	{
		// The built-in splash song loads when Comet starts. It has no file, so it is not
		// added to File > Open recent and cannot be reloaded from disk.
		midiApp->LoadSplashMIDI();
	}

	while (!mainWindow->ShouldClose())
	{
		double frameStartTime = glfwGetTime();

		windowSystem.PollEvents();

		// a continued load starts once the previous one stopped, an archive is listed,
		// a file changed on disk, and a batch render moves to its next file
		PollEntryScan();
		CheckForFileChanges();
		UpdateBatchRender();

		// A load that finished adds its file to File > Open recent. The report becomes valid only
		// when the sequence is applied, so a load that failed never reaches the list.
		if (!isBatchRunning && midiApp)
		{
			const MIDIApp::LoadReport& report = midiApp->GetLastLoadReport();
			if (report.valid && !report.path.empty() && report.path != lastReportedLoadPath)
			{
				lastReportedLoadPath = report.path;
				AddRecentFile(report.path);
			}
		}
		if (!isBatchRunning)
		{
			// A load that failed is reported after the loader stopped, instead of letting its
			// exception escape the loading thread and close the whole app.
			const std::string loadError = midiApp->TakeLoadError();
			if (!loadError.empty() && messageDialog)
				messageDialog->Open("dialog.load_error.title", loadError);
		}
		if (midiApp->WasLocalizationDirty())
		{
			BuildMenuBar();
			SetTitleInfo(midiApp->GetLastLoadedMIDIName());
		}

		midiApp->ApplyPendingRenderer();

		if (!midiApp->IsRendering())
		{
			mainWindow->BeginFrame();
			DetectInput();

			midiApp->RunFrame();
			RenderUI();

			mainWindow->EndFrame();
			mainWindow->Present();

			// dialogs are their own windows now: they render after the main one,
			// and leave the main window's GL/ImGui context current when done
			windowSystem.UpdateChildren();

			MIDIPlayerConfig* config = midiApp->GetConfig();
			if (config->render.GetFPSLimit() >= 15)
			{
				double targetFrameTime = 1.0 / config->render.GetFPSLimit();
				double elapsedFrameTime = glfwGetTime() - frameStartTime;

				if (elapsedFrameTime < targetFrameTime)
				{
					double timeToSleep = targetFrameTime - elapsedFrameTime;
					std::this_thread::sleep_for(std::chrono::duration<double>(timeToSleep));
				}
			}
		}
		else
		{
			// render-to-video: the main window runs at the video's resolution...
			const auto& settings = midiApp->GetCurrentRenderSettings();
			mainWindow->BeginFrame(ImVec2((float)settings.width, (float)settings.height));

			midiApp->RunFrame();
			if (!midiApp->IsRendering())
			{
				ImGui::EndFrame();
				windowSystem.UpdateChildren();
				continue;
			}

			mainWindow->EndFrame(false); // ImGui::Render() only
			// bake note counter into frame, etc.
			midiApp->CaptureFrame();
			mainWindow->Present();

			// ...and the old "second NewFrame/Render pass just for dialogs, after the capture"
			// is gone: the progress dialog is a separate window, so it can never end up in a captured frame
			windowSystem.UpdateChildren();
		}
	}
}

bool MainWindow::CanShowNavigationBar()
{
	MIDIPlayerConfig* config = midiApp->GetConfig();

	if (!IsFullscreen() && !config->navigation.alwaysHideBar) return true;

	double mouseY;
	glfwGetCursorPos(mainWindow->Handle(), nullptr, &mouseY);

	bool isMenuOpen = ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId);
	auto* navBar = midiApp->GetNavigationBar();
	if (mouseY < navBar->GetPosition().y + navBar->GetResolution().y + 5.0 || isMenuOpen) return true;

	return false;
}

void MainWindow::DetectInput()
{
	// ignore key presses while a modal dialog window is open
	if (windowSystem.IsBlocked(mainWindow)) return;

	ImGuiIO& io = ImGui::GetIO();
	for (int key = ImGuiKey_NamedKey_BEGIN; key < ImGuiKey_NamedKey_END; key++)
	{
		const ImGuiKey pressedKey = static_cast<ImGuiKey>(key);
		InputState input;
		input.key = pressedKey;
		input.ctrl = io.KeyCtrl;
		input.shift = io.KeyShift;
		input.alt = io.KeyAlt;

		input.keyDown = ImGui::IsKeyPressed(pressedKey);
		input.keyHold = ImGui::IsKeyDown(pressedKey);
		input.keyUp = ImGui::IsKeyReleased(pressedKey);

		if (input.keyDown || input.keyHold || input.keyUp)
			midiApp->RegisterInput(input);
	}

	// Mouse buttons
	for (int button = 0; button < ImGuiMouseButton_COUNT; ++button)
	{
		InputState input;
		input.mouseButton = button;

		input.mouseDown = ImGui::IsMouseClicked(button);
		input.mouseHold = ImGui::IsMouseDown(button);
		input.mouseUp = ImGui::IsMouseReleased(button);

		if (input.mouseDown || input.mouseHold || input.mouseUp)
			midiApp->RegisterInput(input);
	}
}

void MainWindow::ToggleFullscreen()
{
	mainWindow->ToggleFullscreen();
}

void MainWindow::RenderUI()
{
	if (CanShowNavigationBar()) menuBuilder.Draw();
}

void MainWindow::InitializeTheme()
{
	Fonts::LoadFonts();
	// CometDefaultThemes::DefaultLightMode->ApplyTheme();
}

#undef STB_IMAGE_IMPLEMENTATION