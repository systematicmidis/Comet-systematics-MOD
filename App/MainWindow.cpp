#include "MainWindow.h"
#include "MIDIApp.h"
#include "Diagnosis/DiagnosisDialog.h"
#include "Dialog/LoadingDialog.h"
#include "Dialog/RenderVideoDialog.h"
#include "Dialog/SettingsDialog.h"
#include "Dialog/MessageDialog.h"
#include "Dialog/UpdateDialog.h"
#include "Dialog/ArchiveEntryDialog.h"
#include "Dialog/LoadReportDialog.h"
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
#include <format>

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include "stb_image.h"

#include "icon32.hpp"

MainWindow::MainWindow(const char* title)
{
	this->title = std::string(title);
	updateChecker = std::make_unique<UpdateChecker>();
	midiApp = std::make_unique<MIDIApp>(this);

	// glfw + GL + glad + ImGui context + backends all happen inside OpenWindow
	MIDIPlayerConfig* cfg = midiApp->GetConfig();
	WindowState state;
	state.title = this->title;
	state.width = cfg->render.GetWidth();
	state.height = cfg->render.GetHeight();
	state.rootPanel = false; // the renderer owns the main framebuffer

	mainWindow = windowSystem.OpenWindow(std::move(state));
	if (!mainWindow)
	{
		std::cerr << "Failed to create main window" << std::endl;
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
	CometDefaultThemes::InitializeDefaultThemes();
	InitializeTheme();
	midiApp->BuildFontAtlas(); // builds into the shared atlas (main context is current)

	InitializeDialogs();
	BuildMenuBar();
	InitializeAppResources();

#ifdef COMET_DEBUG
	std::cout << "GL version: " << glGetString(GL_VERSION) << std::endl;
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
	updateDialog = std::make_unique<UpdateDialog>(updateChecker.get(), midiApp->GetLocalization());
	archiveEntryDialog = std::make_unique<ArchiveEntryDialog>(this, midiApp->GetLocalization());
	loadReportDialog = std::make_unique<LoadReportDialog>(midiApp.get());

	for (Dialog* d : std::initializer_list<Dialog*>{
		diagnosisDialog.get(), loadingDialog.get(), renderVideoDialog.get(),
		settingsDialog.get(), messageDialog.get(), updateDialog.get(), archiveEntryDialog.get(),
		loadReportDialog.get() })
	{
		d->Attach(&windowSystem, mainWindow);
	}
}

void MainWindow::OpenMIDIDialog()
{
	std::string outPath;
	// Archives and compressed MIDIs are accepted too; the loader picks the MIDI inside them.
	Utils::ChooseFile(outPath, "mid,midi,kar,7z,001,zip,xz,lzma,gz,bz2,bzip2,zst,zstd,lz4,rar,r00,tar,tgz,tbz,tbz2,txz,cab");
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

	if (!ArchiveLoader::IsArchive(path))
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
	const auto writeTime = std::filesystem::last_write_time(std::filesystem::u8path(path), ec);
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
		scan->entries = ArchiveLoader::ListMidiEntries(path, &scan->error);
		scan->done.store(true);
	}).detach();

	SetTitleInfo("Scanning " + std::filesystem::path(path).filename().string() + "...");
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
	const auto writeTime = std::filesystem::last_write_time(std::filesystem::u8path(lastLoadPath), ec);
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
		std::filesystem::path(options.renderOutput).has_extension();
	const std::filesystem::path output(options.renderOutput);

	if (!singleFile)
	{
		std::error_code ec;
		std::filesystem::create_directories(output, ec);
		if (ec)
		{
			std::cerr << "Could not create the output folder " << output.string() << " ("
				<< ec.message() << ")." << std::endl;
			mainWindow->Close();
			return;
		}
	}

	for (const std::string& input : options.renderInputs)
	{
		RenderJob job;
		job.input = input;
		job.output = singleFile
			? output.string()
			: (output / (std::filesystem::path(input).stem().string() + ".mp4")).string();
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
				<< ": it could not be loaded." << std::endl;
			batchWaitingForLoad = false;
			batchJobIndex++;
			StartNextBatchJob();
			return;
		}

		batchWaitingForLoad = false;

		RenderSettings settings = batchRenderSettings;
		settings.outputPath = batchJobs[batchJobIndex].output;

		const std::string extension = std::filesystem::path(settings.outputPath).extension().string();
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
	fileMenu.AddItem(new MenuButton("Reload", [this]() {
		this->ReloadMIDIFile();
		}));
	fileMenu.AddItem(new MenuButton("Load report", [this]() {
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
	helpMenu.AddItem(new MenuButton(TRANSLATE("menu.help.kofi"), [this]() {
		Utils::OpenURL("https://ko-fi.com/ponluxime");
		}));
	helpMenu.AddItem(new MenuButton(TRANSLATE("menu.help.discord"), []() {
		Utils::OpenURL("https://discord.gg/3QGMZuNpTf");
		}));
			helpMenu.AddItem(new MenuButton(TRANSLATE("menu.help.update"), [this]() {
		if (this->updateDialog) this->updateDialog->Open();
		}));
}

void MainWindow::InitializeAppResources()
{
#ifdef COMET_DEBUG
	std::cout << "Loading app resources" << std::endl;
#endif
	LoadWindowIcon();
	InitPrimitiveShaders();
	midiApp->LoadResources();
#ifdef COMET_DEBUG
	std::cout << "App resources loaded" << std::endl;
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

	while (!mainWindow->ShouldClose())
	{
		double frameStartTime = glfwGetTime();

		windowSystem.PollEvents();

		// a continued load starts once the previous one stopped, an archive is listed,
		// a file changed on disk, and a batch render moves to its next file
		PollEntryScan();
		CheckForFileChanges();
		UpdateBatchRender();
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