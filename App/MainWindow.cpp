#include "MainWindow.h"
#include "MIDIApp.h"
#include "Diagnosis/DiagnosisDialog.h"
#include "Dialog/LoadingDialog.h"
#include "Dialog/RenderVideoDialog.h"
#include "Dialog/SettingsDialog.h"
#include "Dialog/MessageDialog.h"
#include "Dialog/UpdateDialog.h"
#include "Dialog/ArchiveEntryDialog.h"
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
#include "Telemetry/CrashReporter.h"
#include <filesystem>
#include <sstream>

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include <glad/glad.h>

#include "stb_image.h"

#include "icon32.hpp"

namespace
{
	// The GL strings identify the GPU and driver, which is often where renderer crashes live.
	void ReportGraphicsInfo()
	{
		auto glString = [](GLenum name) -> std::string
		{
			const GLubyte* value = glGetString(name);
			return value ? std::string(reinterpret_cast<const char*>(value)) : std::string();
		};

		CrashReporter::SetGraphicsInfo(glString(GL_VENDOR), glString(GL_RENDERER),
			glString(GL_VERSION), glString(GL_SHADING_LANGUAGE_VERSION));
	}
}

MainWindow::MainWindow(const char* title)
{
	this->title = std::string(title);
	this->updateChecker = std::make_unique<UpdateChecker>();
	this->midiApp = std::make_unique<MIDIApp>(this);

	// glfw + GL + glad + ImGui context + backends all happen inside OpenWindow
	MIDIPlayerConfig* cfg = midiApp->GetConfig();
	WindowState state;
	state.title = this->title;
	state.width = cfg->render.GetWidth();
	state.height = cfg->render.GetHeight();
	state.rootPanel = false; // the renderer owns the main framebuffer
	state.vsync = cfg->render.GetVSync();

	mainWindow = windowSystem.OpenWindow(std::move(state));
	if (!mainWindow)
	{
		std::cerr << "Failed to create main window" << std::endl;
		return;
	}
	mainWindow->SetOnResize([this](int w, int h) { midiApp->OnResize(w, h); });

	// these need a current ImGui context, which now exists
	CometDefaultThemes::InitializeDefaultThemes();
	InitializeTheme();
	midiApp->BuildFontAtlas(); // builds into the shared atlas (main context is current)

	InitializeDialogs();
	BuildMenuBar();
	#ifdef COMET_DEBUG
	std::cout << "Loading app resources" << std::endl;
	#endif
	LoadWindowIcon();
	InitPrimitiveShaders();
	midiApp->LoadResources();
	#ifdef COMET_DEBUG
	std::cout << "App resources loaded" << std::endl;
	#endif

	ReportGraphicsInfo();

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
		mainWindow->MakeCurrent(); // midiApp's GL objects are freed right after this body
	}
}

void MainWindow::InitializeDialogs()
{
	diagnosisDialog = std::make_unique<DiagnosisDialog>(midiApp.get());
	loadingDialog = std::make_unique<LoadingDialog>(midiApp.get());
	renderVideoDialog = std::make_unique<RenderVideoDialog>(midiApp.get());
	settingsDialog = std::make_unique<SettingsDialog>(midiApp.get());
	messageDialog = std::make_unique<MessageDialog>();
	updateDialog = std::make_unique<UpdateDialog>(this->updateChecker.get());
	archiveEntryDialog = std::make_unique<ArchiveEntryDialog>(this);

	for (Dialog* d : std::initializer_list<Dialog*>{
		diagnosisDialog.get(), loadingDialog.get(), renderVideoDialog.get(),
		settingsDialog.get(), messageDialog.get(), updateDialog.get(), archiveEntryDialog.get() })
	{
		d->Attach(&windowSystem, mainWindow);
	}
}

void MainWindow::OpenMIDIDialog()
{
	std::string outPath;
	// The CJCMCG chart is handled by the Settings MIDI tab. Archives and compressed MIDIs are
	// accepted too; the loader picks the MIDI inside them.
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

	// Resolve the song's entry before the large-file check. A container with several named songs
	// would otherwise load whichever happened to be largest, so ask once before the loading dialog
	// and before a load can race the picker. A single-song archive has no picker, but its entry
	// still names the song better than the archive's own file name does.
	std::string entry = archiveEntry;
	if (entry.empty())
	{
		std::string archiveError;
		auto entries = ArchiveLoader::ListMidiEntries(path, &archiveError);
		if (entries.size() > 1)
		{
			if (archiveEntryDialog)
			{
				archiveEntryDialog->Open(path, entries);
				return;
			}
		}
		else if (entries.size() == 1)
		{
			entry = entries.front().name;
		}
	}

	this->midiApp->LoadMIDI(path.c_str(), entry);
	if (loadingDialog)
		loadingDialog->Open();
}

void MainWindow::BuildMenuBar()
{
	menuBuilder.Clear();

	Localization* localization = midiApp->GetLocalization();

	SubMenu& fileMenu = menuBuilder.CreateMenu(TRANSLATE("menu.file"));
	fileMenu.AddItem(new MenuButton(TRANSLATE("menu.file.open"), [this]() { this->OpenMIDIDialog(); }));
	fileMenu.AddItem(new MenuButton(TRANSLATE("menu.file.render"), [this]() {
		this->renderVideoDialog->Open();
	}));
	fileMenu.AddItem(new MenuButton(TRANSLATE("menu.file.diagnose"), [this]() {
		this->diagnosisDialog->Open();
	}));
	fileMenu.AddItem(new MenuButton(TRANSLATE("menu.file.screenshot"), [this]() {
		std::cout << "Will be implemented soon" << std::endl;
	}));
	fileMenu.AddItem(new MenuButton(TRANSLATE("menu.file.quit"), [this]() {
		if (mainWindow) mainWindow->Close();
	}));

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
	helpMenu.AddItem(new MenuButton(TRANSLATE("menu.help.update"), [this]() {
		if (this->updateDialog) this->updateDialog->Open();
	}));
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
	titleInfo = midiName.empty()
		? (midiApp ? midiApp->GetLocalization()->Get("title.nomidi", "No MIDI Loaded") : "No MIDI Loaded")
		: midiName;
	if (mainWindow) mainWindow->SetTitle(title + " | " + titleInfo);
}

void MainWindow::Run()
{
	// the main window is null when no usable GL context could be created
	if (!mainWindow) return;

	// launch options
	if (!options.midi.empty())
	{
		LoadMIDIFile(options.midi);
	}

	while (!mainWindow->ShouldClose())
	{
		double frameStartTime = glfwGetTime();

		windowSystem.PollEvents();

		// Rendering a dialog leaves its GL/ImGui context current. Get back to the main one
		// before anything that touches GL or defers a renderer switch.
		mainWindow->MakeCurrent();

		if (midiApp->WasLocalizationDirty())
		{
			BuildMenuBar();
			SetTitleInfo(midiApp->GetLoadedMIDITitle());
		}

		midiApp->ApplyPendingRenderer();

		// A theme picked in the (separate) settings window applies to that window only. Reapply
		// it to the main context here; the dialogs copy the main style every frame.
		const size_t themeID = midiApp->GetConfig()->app.currThemeID;
		if (themeID != appliedThemeID && midiApp->GetThemeList())
		{
			appliedThemeID = themeID;
			mainWindow->MakeCurrent();
			midiApp->GetThemeList()->SetThemeAndApply(themeID);
		}


		if (!midiApp->IsRendering())
		{
			mainWindow->BeginFrame();
			DetectInput();

			midiApp->RunFrame();

			// A load that failed has a reason to show; without this the loading dialog just vanished
			// and the only trace was a line in the console.
			{
				std::string loadError;
				if (midiApp->ConsumeLoadError(loadError))
				{
					if (messageDialog)
						messageDialog->Open("Could not load MIDI", loadError);
				}
			}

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
				mainWindow->EndFrame(false);
				windowSystem.UpdateChildren();
				continue;
			}

			mainWindow->EndFrame(false); // ImGui::Render() only
			// bake note counter into frame, etc.
			midiApp->CaptureFrame();
			mainWindow->Present();

			// the progress/settings dialogs are separate windows, so they can never end up in a
			// captured frame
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
	if (mainWindow) mainWindow->ToggleFullscreen();
}

void MainWindow::RenderUI()
{
	if (CanShowNavigationBar()) menuBuilder.Draw();

	// A renderer switch can convert a packed track store to per-key arrays on a worker. Keep the
	// old renderer usable and show why note density may look different for a few moments.
	if (midiApp && midiApp->IsProcessingVisuals() && !midiApp->IsFileVisualProcessing())
	{
		ImGui::SetNextWindowPos(ImVec2(18.0f, 18.0f), ImGuiCond_Always);
		ImGui::SetNextWindowBgAlpha(0.88f);
		ImGui::Begin("##per_key_preparation", nullptr,
			ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
			ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav);
		ImGui::Text("Processing Visuals...");
		ImGui::ProgressBar(midiApp->GetVisualProcessingProgress(), ImVec2(260.0f, 0.0f));
		ImGui::TextDisabled("The current renderer stays active until this finishes.");
		ImGui::End();
	}
}

void MainWindow::InitializeTheme()
{
	Fonts::LoadFonts();
}

#undef STB_IMAGE_IMPLEMENTATION
