#include "SettingsDialog.h"
#include "Utils.h"
#include "App/MainWindow.h"
#include "Render/MIDIRenderer.h"
#include "Render/MIDIRendererPFA.h"
#include "Render/MIDIRendererSynthesia.h"
#include "Render/MIDIRendererEnhanced.h"
#include "Render/MIDIRendererMIDITrail.h"
#include "Render/MIDIRendererChannels.h"
#include "Render/MIDIRendererVelocities.h"
#include "Render/MIDIRendererCounter.h"
#include "Render/MIDIRendererSheetMusic.h"
#include "Render/NoteCounter/NoteCounterRenderer.h"
#include "DialogMacros.h"
#include "App/UI/Layout/ForumLayout.h"
#include "App/UI/Themes/Themes.h"
#include "App/Localization/Localization.h"
#include "ColorPalette/ColorPaletteList.h"
#include "ResourcePack/ResourcePackList.h"
#include "App/FontList.h"
#include "MIDI/Audio/MIDIAudio.h"
#include "MIDI/MIDISequence.h"
#include "Render/NoteCounter/NoteMultiplier.h"
#include "Telemetry/CrashReporter.h"
#include "Telemetry/CometLog.h"
#include <cstdio>
#include <filesystem>
#include <thread>

namespace
{
	std::string Pow10(int exponent)
	{
		return "1" + std::string((size_t)std::max(0, exponent), '0');
	}

	// A centillion (10^303) times a whole note count is already 312 digits, so anything past this
	// can only come from a typo or from digits piling up in the box.
	constexpr std::size_t MAX_COUNTER_DIGITS = 320;

	// Digits only, no leading zeros. Empty when the box holds nothing usable.
	std::string ParseCount(const char* text)
	{
		std::string digits;
		for (const char* c = text; c != nullptr && *c != '\0'; ++c)
		{
			if (*c >= '0' && *c <= '9')
				digits.push_back(*c);
		}

		const std::size_t firstNonZero = digits.find_first_not_of('0');
		if (firstNonZero == std::string::npos)
			return std::string();

		return digits.substr(firstNonZero);
	}

	// Short enough to sit under a settings row whatever the multiplier has grown to.
	std::string PrettyDigits(const std::string& digits)
	{
		if (digits.size() <= 7)
			return Utils::FormatWithCommas(digits);

		return Utils::AbbreviateBigNumber(digits);
	}

	// How many digits the multiplier currently has (NormalizeDecimalDigits never returns empty).
	std::size_t SignificantDigits(const std::string& digits)
	{
		return Utils::NormalizeDecimalDigits(digits).size();
	}

	// "Track 7 - Melody", kept short enough for the settings label column.
	std::string TrackLabel(const std::string& prefix, std::size_t track, const std::string& name)
	{
		std::string label = prefix + " " + std::to_string(track + 1);
		if (name.empty())
			return label;

		std::string shown = name;
		if (shown.size() > 14)
			shown = shown.substr(0, 13) + ".";

		return label + " - " + shown;
	}

	const ImVec4 WARNING_COLOR(1.0f, 0.45f, 0.35f, 1.0f);
}

namespace
{
	template <typename Enum, typename DrawContentFn>
	void DrawSubTabs(const char* id, const char* heading,
		Enum& selected, float sidebarWidth,
		std::initializer_list<std::pair<const char*, Enum>> tabs,
		DrawContentFn&& drawContent)
	{
		ImGui::PushID(id);

		// Left sidebar
		ImGui::BeginChild("Sidebar", ImVec2(sidebarWidth, 0.0f),
			ImGuiChildFlags_Borders);

		{
			const ImVec4 headingColor = ImGui::GetStyleColorVec4(ImGuiCol_Text);

			ImGui::TextColored(
				ImVec4(headingColor.x, headingColor.y, headingColor.z, 0.5f), "%s", heading);

			ImGui::Spacing();

			for (const auto& [label, value] : tabs)
			{
				if (ImGui::Selectable(label, selected == value)) selected = value;
			}
		}
		ImGui::EndChild();

		ImGui::SameLine();

		// Right content panel
		ImGui::BeginChild("Content", ImVec2(0.0f, 0.0f), ImGuiChildFlags_Borders);
		{
			drawContent();
		}
		ImGui::EndChild();

		ImGui::PopID();
	}
}

void SettingsDialog::DrawContent()
{
	Localization* localization = app->GetLocalization();
	const float footerHeight =
		ImGui::GetFrameHeightWithSpacing() + 2.0f * ImGui::GetStyle().ItemSpacing.y;

	if (ImGui::BeginChild("SettingsBody", ImVec2(0.0, -footerHeight), ImGuiChildFlags_None))
	{
		if (ImGui::BeginTabBar("MainTabs"))
		{
			if (ImGui::BeginTabItem(TRANSLATE("dialog.settings.app").c_str()))
			{
				DrawAppTab();

				ImGui::EndTabItem();
			}
			if (ImGui::BeginTabItem(TRANSLATE("dialog.settings.visual").c_str()))
			{
				DrawVisualTab();

				ImGui::EndTabItem();
			}
			if (ImGui::BeginTabItem(TRANSLATE("dialog.settings.audio").c_str()))
			{
				DrawAudioTab();

				ImGui::EndTabItem();
			}
			if (ImGui::BeginTabItem(TRANSLATE("dialog.settings.midi").c_str()))
			{
				DrawMIDITab();

				ImGui::EndTabItem();
			}
			if (ImGui::BeginTabItem(localization->Get("dialog.settings.mod", "Mod").c_str()))
			{
				DrawModTab();

				ImGui::EndTabItem();
			}
			ImGui::EndTabBar();
		}
	}

	ImGui::EndChild();
	ImGui::Separator();
	if (ImGui::Button(TRANSLATE("dialog.applyclose").c_str()))
	{
		// "Apply" really does write the settings out: without this the file was only written on a
		// clean exit, so a kill or a crash lost every change made in the dialog.
		app->SaveSettings();
		Close();
	}
}

void SettingsDialog::DrawAppTab()
{
	auto config = app->GetConfig();
	ThemesList* themesList = app->GetThemeList();
	Localization* localization = app->GetLocalization();
	auto T = [&](const char* key, const char* fallback) { return localization->Get(key, fallback); };

	enum AppSubTab
	{
		General,
		Theme,
		Navigation,
		CrashReports
	};

	static AppSubTab appSubTab = General;

	DrawSubTabs("AppSettings", localization->Get("dialog.settings.app.header", "APP SETTINGS").c_str(),
		appSubTab, 200.0f, {
			{ TRANSLATE("dialog.settings.app.general").c_str(), General },
			{ TRANSLATE("dialog.settings.app.theme").c_str(), Theme },
			{ TRANSLATE("dialog.settings.app.nav").c_str(), Navigation },
			{ localization->Get("dialog.settings.app.crash", "Crash Reports").c_str(), CrashReports }
		},
		[&] {
			switch (appSubTab)
			{
			case General:
			{
				SECTION_HEADER(T("dialog.settings.app.general.rendering", "Rendering").c_str());

				BEGIN_SECTION("##renderSec")
				{
					SETUP_SECTION;
					SECTION_ENTRY(SECTION_LABEL(T("dialog.settings.app.general.vsync", "VSync").c_str()),
						{
							bool vsync = config->render.GetVSync();
							if (ImGui::Checkbox("##vsync", &vsync))
							{
								config->render.SetVSync(vsync);
								glfwSwapInterval(vsync);
							}
						});

					SECTION_ENTRY({ SECTION_LABEL(T("dialog.settings.app.general.fps", "FPS Limit").c_str()); ImGui::SetItemTooltip("%s", T("dialog.settings.app.general.fps.tooltip", "When set to 0 then the FPS will be uncapped").c_str()); },
						{
							int fpsLimit = config->render.GetFPSLimit();
							if (ImGui::InputInt("##fpsLimit", &fpsLimit))
							{
								config->render.SetFPSLimit(fpsLimit);
							}
						});
						END_SECTION;
				}

				ImGui::Spacing();
				SECTION_HEADER(T("dialog.settings.app.general.config", "Config health").c_str());

				ImGui::Text(T("dialog.settings.app.general.config.version", "Config version %d").c_str(), config->version);
				if (config->ignoredConfigSections.empty())
					ImGui::TextDisabled("%s", T("dialog.settings.app.general.config.none", "No legacy sections found.").c_str());
				else
				{
					std::string names;
					for (const std::string& section : config->ignoredConfigSections)
						names += (names.empty() ? "" : ", ") + section;

					ImGui::TextDisabled(T("dialog.settings.app.general.config.ignored", "Ignored legacy sections: %s").c_str(), names.c_str());
				}

				break;
			}
			case Theme:
			{
				size_t themeIdx = 0;

				if (ImGui::Button(T("dialog.settings.app.theme.reload", "Reload theme list").c_str()))
				{
					themesList->ReloadThemesList();
					config->app.currThemeID = themesList->GetCurrentThemeIndex();
				}

				ImGui::SameLine();

				if (ImGui::Button(T("dialog.settings.app.theme.open", "Open themes folder").c_str()))
					themesList->OpenThemeListFolder();

				ImGui::Separator();

				for (const auto& theme : themesList->GetThemesList())
				{
					AppTheme* themePtr = theme.get();
					bool isSelected = themePtr == themesList->GetCurrentTheme();
					ImGui::PushID(themePtr);

					float width = ImGui::GetContentRegionAvail().x;
					float height = 50.0f;
					ImVec2 pos = ImGui::GetCursorScreenPos();

					if (ImGui::Selectable("##themeBtn", isSelected, 0, ImVec2(width, height)))
					{
						app->GetThemeList()->SetThemeAndApply(themeIdx);

						ThemeInfo& themeInfo = themePtr->info;
						std::cout << "Loaded \"" << themeInfo.name << "\"" << std::endl
							<< "  By " << themeInfo.author << std::endl
							<< "  Desc:" << themeInfo.description << std::endl
							<< "  Version: " << themeInfo.version << std::endl;

						config->app.currThemeID = themeIdx;
					}

					bool isHovered = ImGui::IsItemHovered();
					ImDrawList* drawList = ImGui::GetWindowDrawList();

					// draw card background
					auto toU32 = [](const ImVec4& color) { return ImGui::ColorConvertFloat4ToU32(color); };

					ImVec4 selectColor = ImGui::GetStyleColorVec4(ImGuiCol_TabSelectedOverline);
					selectColor.w = 20;
					ImU32 bgColor = isSelected ? toU32(selectColor) : (isHovered ? IM_COL32(150, 150, 150, 30) : IM_COL32(0, 0, 0, 0));
					drawList->AddRect(pos, ImVec2(pos.x + width, pos.y + height), ImGui::GetColorU32(isSelected ? ImGuiCol_CheckMark : ImGuiCol_Border), 4.0f, 0, 2.0f);

					// draw swatch previews for controls n stuff
					float swatchSize = 26.0f;
					float padding = 12.0f;
					ImVec2 swatchPos = ImVec2(pos.x + padding, pos.y + (height - swatchSize) * 0.5f);

					ImU32 outlineColor = IM_COL32(50, 50, 50, 100);

					// bg swatch
					drawList->AddRectFilled(swatchPos, ImVec2(swatchPos.x + swatchSize, swatchPos.y + swatchSize), toU32(theme->colors.background), 4.0f);
					drawList->AddRect(swatchPos, ImVec2(swatchPos.x + swatchSize, swatchPos.y + swatchSize), outlineColor, 4.0f);
					swatchPos.x += swatchSize + 4;

					// control swatch
					drawList->AddRectFilled(swatchPos, ImVec2(swatchPos.x + swatchSize, swatchPos.y + swatchSize), toU32(theme->colors.controlBase), 4.0f);
					drawList->AddRect(swatchPos, ImVec2(swatchPos.x + swatchSize, swatchPos.y + swatchSize), outlineColor, 4.0f);
					swatchPos.x += swatchSize + 4;

					// accent swatch
					drawList->AddRectFilled(swatchPos, ImVec2(swatchPos.x + swatchSize, swatchPos.y + swatchSize), toU32(theme->colors.accent), 4.0f);
					drawList->AddRect(swatchPos, ImVec2(swatchPos.x + swatchSize, swatchPos.y + swatchSize), outlineColor, 4.0f);
					swatchPos.x += swatchSize + 4;

					// draw theme's name and author
					ImVec2 textPos = ImVec2(swatchPos.x + 15.0f, pos.y + 8.0f);
					drawList->AddText(textPos, ImGui::GetColorU32(ImGuiCol_Text), theme->info.name.c_str());

					ImVec2 subTextPos = ImVec2(textPos.x, textPos.y + ImGui::GetTextLineHeight() + 2.0f);
					const std::string themeBy = T("dialog.settings.app.theme.by", "by") + " " + theme->info.author;
					drawList->AddText(subTextPos, ImGui::GetColorU32(ImGuiCol_TextDisabled), themeBy.c_str());

					ImGui::PopID();
					themeIdx++;
				}

				break;
			}
			case Navigation:
			{
				BEGIN_SECTION("##navi")
				{
					SETUP_SECTION;

					SECTION_ENTRY(
						TABLE_LABEL_TOOLTIP(
							T("dialog.settings.app.nav.hide", "Always hide navigation bar").c_str(),
							T("dialog.settings.app.nav.hide.tooltip", "Enabling this will always hide the menu/navigation bar, unless the mouse is near it.").c_str()
						),
						ImGui::Checkbox("##hideNavigationbar", &config->navigation.alwaysHideBar);
					);

					SECTION_ENTRY(
						SECTION_LABEL(T("dialog.settings.app.nav.forward", "Jump forward secs").c_str()),
						{
							float jumpForwardSecs = config->navigation.seekForwardSeconds;
							if (ImGui::InputFloat("##forwardSecs", &jumpForwardSecs, ImGuiInputTextFlags_NoHorizontalScroll))
							{
								config->navigation.seekForwardSeconds = std::clamp(jumpForwardSecs, 0.0001f, 10.0f);
							}
						}
					);

					SECTION_ENTRY(
						SECTION_LABEL(T("dialog.settings.app.nav.backward", "Jump backward secs").c_str()),
						{
							float jumpBackwardSecs = config->navigation.seekBackwardSeconds;
							if (ImGui::InputFloat("##backwardSecs", &jumpBackwardSecs, ImGuiInputTextFlags_NoHorizontalScroll))
							{
								config->navigation.seekBackwardSeconds = std::clamp(jumpBackwardSecs, 0.0001f, 10.0f);
							}
						}
					);

					END_SECTION;
				}

				break;
			}
			case CrashReports:
			{
				DrawCrashReportsTab();

				break;
			}
			}
		});
}

void SettingsDialog::ApplyCrashConfiguration(bool saveNow)
{
	app->UpdateCrashContext();

	// Crash-log settings are saved immediately: if Comet dies, the usual save on exit never
	// happens, so the switch must already be on disk.
	if (saveNow)
		app->GetConfig()->SaveConfig();
}

void SettingsDialog::DrawCrashReportsTab()
{
	auto config = app->GetConfig();
	Localization* localization = app->GetLocalization();
	auto T = [&](const char* key, const char* fallback) { return localization->Get(key, fallback); };

	SECTION_HEADER(T("dialog.settings.app.crash.title", "Crash logs").c_str());

	ImGui::TextWrapped("%s", T("dialog.settings.app.crash.intro",
		"When Comet crashes it can write a .log file with the exception, call stack and recent "
		"console output. Nothing is uploaded: send the file in the Systematics Discord when you "
		"report the crash. Logging is off until you turn it on.").c_str());

	ImGui::Spacing();

	bool enabled = config->crashReports.enabled;
	if (ImGui::Checkbox(T("dialog.settings.app.crash.enable", "Write a crash log when Comet crashes").c_str(), &enabled))
	{
		config->crashReports.enabled = enabled;
		ApplyCrashConfiguration(true);
	}

	ImGui::SetItemTooltip("%s", T("dialog.settings.app.crash.enable.tooltip",
		"The log is written to the folder below. Nothing is captured while this is off.").c_str());

	ImGui::Spacing();
	ImGui::Separator();
	ImGui::Spacing();

	if (ImGui::Button(T("dialog.settings.app.crash.test", "Write test log").c_str()))
	{
		const std::string path = CrashReporter::WriteLog(CrashReporter::KIND_TEST,
			T("dialog.settings.app.crash.test.message", "Test log written from the Settings dialog."));
		crashLogMessage = path.empty()
			? T("dialog.settings.app.crash.test.error", "Could not write a log file. Check that the folder is writable.")
			: T("dialog.settings.app.crash.test.wrote", "Wrote") + " " + path;
	}

	ImGui::SameLine();
	if (ImGui::Button(T("dialog.settings.app.crash.open", "Open log folder").c_str()))
		Utils::OpenFolder(CrashReporter::LogDirectory());

	ImGui::SameLine();
	if (ImGui::Button(T("dialog.settings.app.crash.copy", "Copy folder path").c_str()))
		ImGui::SetClipboardText(CrashReporter::LogDirectory().c_str());

	if (!crashLogMessage.empty())
		ImGui::TextWrapped("%s", crashLogMessage.c_str());

	ImGui::Spacing();
	ImGui::TextWrapped(T("dialog.settings.app.crash.folder", "Folder: %s").c_str(), CrashReporter::LogDirectory().c_str());

	ImGui::Spacing();
	if (ImGui::CollapsingHeader(T("dialog.settings.app.crash.what", "What is in the log?").c_str()))
	{
		ImGui::BulletText("%s", T("dialog.settings.app.crash.what.0", "Comet version, build type and compiler").c_str());
		ImGui::BulletText("%s", T("dialog.settings.app.crash.what.1", "Windows version, architecture, CPU, memory, locale and timezone").c_str());
		ImGui::BulletText("%s", T("dialog.settings.app.crash.what.2", "GPU vendor, renderer and OpenGL version").c_str());
		ImGui::BulletText("%s", T("dialog.settings.app.crash.what.3", "Exception code, faulting module and address").c_str());
		ImGui::BulletText("%s", T("dialog.settings.app.crash.what.4", "A symbolised call stack, with file and line where a .pdb is available").c_str());
		ImGui::BulletText("%s", T("dialog.settings.app.crash.what.5", "The loaded MIDI's path, note count, track count and length").c_str());
		ImGui::BulletText("%s", T("dialog.settings.app.crash.what.6", "Playback and render state, plus a snapshot of the settings").c_str());
		ImGui::BulletText(T("dialog.settings.app.crash.what.7", "The last %d lines Comet printed to the console").c_str(), (int)CometLog::MAX_LINES);
	}
}

void SettingsDialog::DrawVisualTab()
{
	auto config = app->GetConfig();
	Localization* localization = app->GetLocalization();
	auto T = [&](const char* key, const char* fallback) { return localization->Get(key, fallback); };

	ImGui::TextUnformatted(TRANSLATE("dialog.settings.visual.disclaimer").c_str());
	ImGui::Separator();

	enum VisualSubTab
	{
		Renderer,
		NoteColors,
		CounterAndStats
	};

	static VisualSubTab visualSubTab = Renderer;

	DrawSubTabs("VisualSettings", TRANSLATE("dialog.settings.visual.header").c_str(),
		visualSubTab, 160.0f, {
			{ TRANSLATE("dialog.settings.visual.renderer").c_str(), Renderer },
			{ TRANSLATE("dialog.settings.visual.colors").c_str(), NoteColors },
			{ TRANSLATE("dialog.settings.visual.counter").c_str(), CounterAndStats }
		},
		[&] {
			switch (visualSubTab)
			{
			case Renderer:
			{
				MIDIPlayerConfig* config = app->GetConfig();
				RendererType currRenderer = config->render.GetCurrentRenderer();

				BEGIN_SECTION("##renderer")
				{
					SETUP_SECTION;

					#define RENDERER_COMBO_ENTRY(enumTarget, target) \
						if (ImGui::Selectable(ToString(enumTarget).c_str(), currRenderer == enumTarget)) \
						{ \
							if (currRenderer != enumTarget) \
							{ \
								config->render.SetCurrentRenderer(enumTarget); \
								app->SetRenderer<target>(); \
							} \
						}

					SECTION_ENTRY(
						SECTION_LABEL(T("dialog.settings.visual.renderer", "Renderer").c_str()),
						{
							std::string currentRenderer = ToString(currRenderer);
							if (ImGui::BeginCombo("##rendererCombo", currentRenderer.c_str()))
							{

								RENDERER_COMBO_ENTRY(RendererType::PFA, MIDIRendererPFA);
								RENDERER_COMBO_ENTRY(RendererType::Synthesia, MIDIRendererSynthesia);
								RENDERER_COMBO_ENTRY(RendererType::Textured, MIDIRenderer);
								RENDERER_COMBO_ENTRY(RendererType::Enhanced, MIDIRendererEnhanced);
								RENDERER_COMBO_ENTRY(RendererType::MIDITrail, MIDIRendererMIDITrail);
								RENDERER_COMBO_ENTRY(RendererType::Channels, MIDIRendererChannels);
								RENDERER_COMBO_ENTRY(RendererType::Velocities, MIDIRendererVelocities);
								RENDERER_COMBO_ENTRY(RendererType::CounterOnly, MIDIRendererCounter);
								RENDERER_COMBO_ENTRY(RendererType::SheetMusic, MIDIRendererSheetMusic);

								ImGui::EndCombo();
							}
						}
					);

#undef RENDERER_COMBO_ENTRY

					END_SECTION;
				}

				ImGui::Spacing();

				// The score view is shared by every renderer, so it lives outside the
				// per-renderer settings rather than in the Synthesia tab.
				const bool sheetMusicRenderer = config->render.GetCurrentRenderer() == RendererType::SheetMusic;
				BEGIN_SECTION("##scoreView")
				{
					SETUP_SECTION;
					if (sheetMusicRenderer) ImGui::BeginDisabled();
					SECTION_ENTRY(SECTION_LABEL(localization->Get("renderer.synthesia.sheet", "Sheet music").c_str()),
						{
							ImGui::Checkbox("##showScore", &config->render.showScore);
						});

					// Height of the score page as a share of the window. The notation is engraved
					// from this height, so the slider also controls how large the staff is.
					SECTION_ENTRY(SECTION_LABEL(localization->Get("renderer.synthesia.sheetSize", "Sheet music size").c_str()),
						{
							ImGui::SetNextItemWidth(-1.0f);
							ImGui::SliderInt("##scoreScale", &config->render.scoreScale, 15, 100, "%d%% of screen");
						});
					if (sheetMusicRenderer) ImGui::EndDisabled();
					END_SECTION;
				}
				if (sheetMusicRenderer)
					ImGui::TextDisabled("%s", T("dialog.settings.visual.score.warning",
						"The Sheet Music renderer always fills the window with the score.").c_str());

				ImGui::Spacing();

				if (ImGui::CollapsingHeader(T("dialog.settings.visual.renderer.settings", "Renderer Settings").c_str(), ImGuiTreeNodeFlags_DefaultOpen))
				{
					app->GetRenderer()->RenderSettings();
				}

				break;
			}
			case NoteColors:
			{
				ColorPaletteList* colorList = app->GetColorList();
				auto* config = app->GetConfig();

				if (colorList != nullptr)
				{
					bool setColorsFromPack = false;
					bool setColorsFromList = false;

					BEGIN_SECTION("##noteColors")
					{
						SETUP_SECTION;

						SECTION_ENTRY(
							SECTION_LABEL(T("dialog.settings.visual.colors.use", "Use colors from").c_str()),
							if (ImGui::RadioButton(T("dialog.settings.visual.colors.use.0", "Resource pack").c_str(), !config->render.GetUseColorsFromImage()))
							{
								config->render.SetUseColorsFromImage(false);
								setColorsFromPack = true;
							}

						if (ImGui::RadioButton(T("dialog.settings.visual.colors.use.1", "Color list").c_str(), config->render.GetUseColorsFromImage()))
						{
							config->render.SetUseColorsFromImage(true);
							setColorsFromList = true;
						}
							);

						if (setColorsFromList)
						{
							auto& entry = colorList->GetCurrentPalette();
							app->GetRenderer()->LoadColors(entry.palette);
						}
						else if (setColorsFromPack)
						{
							ResourcePackList* packList = app->GetPackList();
							auto currPack = packList->GetActivePack();
							auto noteColors = currPack->GetStream("noteColors.png");

							auto& colorAsset = app->GetRenderer()->GetColorAsset();
							if (noteColors != nullptr)
							{
								colorAsset.LoadColors(noteColors, currPack->GetNoteInfo()->loopColors);
							}
							else
							{
								colorAsset.ResetColors();
								colorAsset.LoadColors();
							}
						}

						END_SECTION;
					}

					SECTION_HEADER(T("dialog.settings.visual.colors.palette", "Palette list").c_str());

					ImGui::BeginDisabled(!config->render.GetUseColorsFromImage());
					if (ImGui::Button(T("dialog.settings.visual.colors.refresh", "Refresh palette list").c_str()))
					{
						colorList->ReloadList();
						auto& entry = colorList->GetCurrentPalette();
						app->GetRenderer()->LoadColors(entry.palette);
					}
					ImGui::SameLine();
					if (ImGui::Button(T("dialog.settings.visual.colors.open", "Open palette folder").c_str()))
					{
						Utils::OpenFolder("./colors");
					}

					ImGui::Spacing();

					auto& palettes = colorList->GetPalettes();
					const ColorPaletteEntry& currPalette = colorList->GetCurrentPalette();

					ImGui::BeginChild("PaletteScroll", ImVec2(0, 260), true, ImGuiWindowFlags_HorizontalScrollbar);
					ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8, 8));

					for (size_t i = 0; i < palettes.size(); ++i)
					{
						const auto& palette = palettes[i];
						bool isActivePalette = (&palette == &currPalette);

						ImGui::PushID((int)i);
						ImGui::BeginGroup();

						ImVec2 cardSize(ImGui::GetContentRegionAvail().x, 62.0f);
						if (ImGui::Selectable("##palette_card", isActivePalette,
							0, cardSize))
						{
							colorList->SetPalette(i);
							config->render.paletteID = i;
							app->GetRenderer()->GetColorAsset().LoadColors(palette.palette, true);
						}

						ImDrawList* dl = ImGui::GetWindowDrawList();
						ImVec2 min = ImGui::GetItemRectMin();
						ImVec2 max = ImGui::GetItemRectMax();

						ImU32 bg = isActivePalette
							? ImGui::GetColorU32(ImGuiCol_FrameBgActive)
							: ImGui::GetColorU32(ImGuiCol_FrameBg);

						dl->AddRect(min, max, ImGui::GetColorU32(isActivePalette ? ImGuiCol_CheckMark : ImGuiCol_Border), 4.0f, 0, 2.0f);

						// Palette name
						ImVec2 textPos(min.x + 12.0f, min.y + 10.0f);
						dl->AddText(textPos, ImGui::GetColorU32(ImGuiCol_Text), palette.name.c_str());

						// Small color preview strip
						float swatchY = min.y + 34.0f;
						float swatchW = 26.0f;
						float swatchH = 14.0f;
						float swatchX = min.x + 12.0f;
						const int previewCount = (int)std::min<size_t>(10, palette.palette.size());

						for (int s = 0; s < previewCount; ++s)
						{
							const auto& c = palette.palette[s];
							ImU32 col = IM_COL32(c[0] * 255, c[1] * 255, c[2] * 255, 255);

							ImVec2 a(swatchX + s * (swatchW + 4.0f), swatchY);
							ImVec2 b(a.x + swatchW, a.y + swatchH);
							dl->AddRectFilled(a, b, col, 4.0f);
							dl->AddRect(a, b, IM_COL32(0, 0, 0, 60), 4.0f);
						}

						if (isActivePalette)
						{
							ImVec2 badgePos(max.x - 72.0f, min.y + 10.0f);
							dl->AddText(badgePos, ImGui::GetColorU32(ImGuiCol_CheckMark), T("dialog.settings.visual.colors.inuse", "In use").c_str());
						}

						ImGui::EndGroup();
						ImGui::PopID();
					}

					ImGui::PopStyleVar();
					ImGui::EndChild();

					BEGIN_SECTION("##noteColorsEnd")
					{
						SETUP_SECTION;

						SECTION_ENTRY(
							SECTION_LABEL(T("dialog.settings.visual.colors.loop", "Loop colors").c_str()),
							if (ImGui::Checkbox("##loopColors", &config->render.loopColors))
							{
								auto& currPalette = colorList->GetCurrentPalette();
								ColorAsset& colorAsset = app->GetRenderer()->GetColorAsset();
								colorAsset.LoadColors(currPalette.palette, config->render.loopColors);
							}
								);

						SECTION_ENTRY(
							SECTION_LABEL(T("dialog.settings.visual.colors.shuffle", "Shuffle colors").c_str()),
							if (ImGui::Checkbox("##shuffleColors", &config->render.shuffleColors))
							{
								ColorAsset& colorAsset = app->GetRenderer()->GetColorAsset();
								if (config->render.shuffleColors)
									colorAsset.ShuffleColors((uint32_t)config->render.shuffleSeed);
								else
									colorAsset.RestoreColors();
							}
								);

						if (config->render.shuffleColors)
						{
							SECTION_ENTRY(
								SECTION_LABEL(T("dialog.settings.visual.colors.seed", "Seed").c_str()),
								if (ImGui::InputInt("##shuffleSeed", &config->render.shuffleSeed))
								{
									if (config->render.shuffleSeed < 0) config->render.shuffleSeed = 0;
									ColorAsset& colorAsset = app->GetRenderer()->GetColorAsset();
									if (config->render.shuffleColors) colorAsset.ShuffleColors((uint32_t)config->render.shuffleSeed);
								}
									);
						}

						END_SECTION;
					}
					ImGui::EndDisabled();
				}

				break;
			}
			case CounterAndStats:
			{
				MIDIPlayerConfig* config = app->GetConfig();
				NoteCounterInfo* counter = app->GetNoteCounterInfo();
				FontList* fontList = app->GetFontList();
				std::vector<FontEntry>& fonts = fontList->GetFonts();

				const NoteCounterAlignment alignment = config->overlayInfo.overlayAlignment;
				const NoteCounterStyle style = config->overlayInfo.overlayStyle;

				SECTION_HEADER(T("dialog.settings.visual.counter.appearance", "Appearance").c_str());

				BEGIN_SECTION("##nc_appearance")
				{
					SETUP_SECTION;

					SECTION_ENTRY(
						SECTION_LABEL(T("dialog.settings.visual.counter.showcounter", "Show note counter").c_str()),
						ImGui::Checkbox("##showNoteCounter", &config->render.showCounter);
					);

					SECTION_ENTRY(
						SECTION_LABEL(T("dialog.settings.visual.counter.showstats", "Show statistics").c_str()),
						ImGui::Checkbox("##showStats", &config->render.showStats);
					);

					SECTION_ENTRY(
						SECTION_LABEL(T("dialog.settings.visual.counter.scale", "Scale").c_str()),
						{
							ImGui::SliderFloat(
								"##counterScale",
								&config->overlayInfo.scale,
								config->overlayInfo.MIN_SCALE,
								config->overlayInfo.MAX_SCALE
							);
						}
					);

					SECTION_ENTRY(
						SECTION_LABEL(T("dialog.settings.visual.counter.align", "Alignment").c_str()),
						{

							if (ImGui::RadioButton(
								T("dialog.settings.visual.counter.align.0", "Top Left").c_str(),
								alignment == NoteCounterAlignment::TopLeft))
							{
								config->overlayInfo.overlayAlignment = NoteCounterAlignment::TopLeft;
							}

							ImGui::BeginDisabled(
								style != NoteCounterStyle::MIDITrail
							);

							ImGui::SameLine();

							if (ImGui::RadioButton(
								T("dialog.settings.visual.counter.align.1", "Top Center").c_str(),
								alignment == NoteCounterAlignment::TopCenter))
							{
								config->overlayInfo.overlayAlignment = NoteCounterAlignment::TopCenter;
							}

							ImGui::EndDisabled();

							ImGui::SameLine();

							if (ImGui::RadioButton(
								T("dialog.settings.visual.counter.align.2", "Top Right").c_str(),
								alignment == NoteCounterAlignment::TopRight))
							{
								config->overlayInfo.overlayAlignment = NoteCounterAlignment::TopRight;
							}
						}
					);

					SECTION_ENTRY(
						SECTION_LABEL(T("dialog.settings.visual.counter.blur", "Blur behind").c_str()),
						ImGui::Checkbox(
							"##blurBehind",
							&config->overlayInfo.blurBehind
						);
					);

					SECTION_ENTRY(SECTION_LABEL(T("dialog.settings.visual.counter.font", "Font").c_str()),
						{
							const FontEntry* selectedFont =
								fontList->FindFont(config->overlayInfo.selectedFontPath);
							const bool fontSelected = !config->overlayInfo.selectedFontPath.empty();
							const bool fontLoadFailed = selectedFont == nullptr || selectedFont->font == nullptr;
							std::string currentFontName = !fontSelected
								? T("dialog.settings.visual.counter.font.default", "Default")
								: (fontLoadFailed ? T("dialog.settings.visual.counter.font.unavailable", "Unavailable") : selectedFont->name);

							if (ImGui::BeginCombo(
								"##counterFontCombo",
								currentFontName.c_str()))
							{
								if (ImGui::Selectable(
									T("dialog.settings.visual.counter.font.default", "Default").c_str(),
									config->overlayInfo.selectedFontPath.empty()))
								{
									config->overlayInfo.selectedFontPath.clear();
								}

								for (const auto& f : fonts)
								{
									const bool isSelected =
										FontPathsMatch(config->overlayInfo.selectedFontPath, f.path);

									if (ImGui::Selectable(
										f.name.c_str(),
										isSelected))
									{
										config->overlayInfo.selectedFontPath = f.path;
									}

									if (isSelected)
										ImGui::SetItemDefaultFocus();
								}

								ImGui::EndCombo();
							}

							if (fontSelected && fontLoadFailed)
							{
								ImGui::PushStyleColor(ImGuiCol_Text, WARNING_COLOR);
								ImGui::TextWrapped("%s", T("dialog.settings.visual.counter.font.error",
									"Selected font could not be loaded. Using the default font.").c_str());
								ImGui::PopStyleColor();
								ImGui::SetItemTooltip("%s", T("dialog.settings.visual.counter.font.error.tooltip",
									"Check that the file still exists in the font folder and is a valid .ttf or "
									".otf, then reopen Settings.").c_str());
							}
						});

					SECTION_ENTRY(SECTION_LABEL(T("dialog.settings.visual.counter.font.directory", "Font directory").c_str()),
						{
							if (ImGui::Button(T("general.open", "Open").c_str()))
							{
								Utils::OpenFolder("./assets/fonts/");
							}
						});

					END_SECTION;
				}

				SECTION_HEADER(T("dialog.settings.visual.counter.style", "Style").c_str());

				BEGIN_SECTION("##nc_style")
				{
					SETUP_SECTION;

					SECTION_ENTRY(
						SECTION_LABEL(T("dialog.settings.visual.counter.style", "Style").c_str()),
						{
							if (ImGui::RadioButton(
								T("dialog.settings.visual.counter.style.0", "Ultralight MIDI Player").c_str(),
								style == NoteCounterStyle::UMP))
							{
								config->overlayInfo.overlayStyle = NoteCounterStyle::UMP;

								if (config->overlayInfo.overlayAlignment == NoteCounterAlignment::TopCenter)
								{
									config->overlayInfo.overlayAlignment = NoteCounterAlignment::TopRight;
								}
							}

							ImGui::SameLine();

							if (ImGui::RadioButton(
								T("dialog.settings.visual.counter.style.1", "MIDITrail").c_str(),
								style == NoteCounterStyle::MIDITrail))
							{
								config->overlayInfo.overlayStyle = NoteCounterStyle::MIDITrail;
							}
						}
					);

					SECTION_ENTRY(
						SECTION_LABEL(T("dialog.settings.visual.counter.background", "Background color").c_str()),
						{
							ImVec4 backgroundColor = config->overlayInfo.backgroundCol;
							if (ImGui::ColorEdit4("##ncBg", &backgroundColor.x, ImGuiColorEditFlags_AlphaBar))
							{
								config->overlayInfo.backgroundCol = backgroundColor;
							}
						}
					);

					SECTION_ENTRY(
						SECTION_LABEL(T("dialog.settings.visual.counter.text", "Text color").c_str()),
						{
							ImVec4 textColor = config->overlayInfo.textCol;
							if (ImGui::ColorEdit3("##ncTxtCol", &textColor.x))
							{
								config->overlayInfo.textCol = textColor;
							}
						}
					);

					END_SECTION;
				}

				SECTION_HEADER(T("dialog.settings.visual.counter.fields", "Fields").c_str());
				ImGui::TextDisabled("%s", T("dialog.settings.visual.counter.fields.help",
					"Fields marked with an asterisk (*) are omitted from video renders.").c_str());
				ImGui::Spacing();

				BEGIN_SECTION("##nc_fields")
				{
					ImGui::TableNextRow();
					ImGui::TableSetColumnIndex(0); ImGui::Checkbox(T("counter.tick", "Tick").c_str(), &counter->tick.shown);
					ImGui::TableSetColumnIndex(1); ImGui::Checkbox(T("counter.time", "Time").c_str(), &counter->timeSeconds.shown);

					ImGui::TableNextRow();
					ImGui::TableSetColumnIndex(0); ImGui::Checkbox(T("counter.bpm", "BPM").c_str(), &counter->bpm.shown);
					ImGui::TableSetColumnIndex(1); ImGui::Checkbox(T("counter.notes", "Notes").c_str(), &counter->notesPassed.shown);

					ImGui::TableNextRow();
					ImGui::TableSetColumnIndex(0); ImGui::Checkbox(T("counter.nps", "NPS").c_str(), &counter->notesPerSecond.shown);
					ImGui::TableSetColumnIndex(1); ImGui::Checkbox(T("counter.poly", "Polyphony").c_str(), &counter->polyphony.shown);

					END_SECTION;
				}

				SECTION_HEADER(T("dialog.settings.visual.counter.graph", "Graph").c_str());
				ImGui::TextDisabled("%s", T("dialog.settings.visual.counter.graph.help",
					"A scrolling line graph of NPS (red) and polyphony (cyan), drawn on the left by default. "
					"Its numbers use the font chosen above.").c_str());
				ImGui::Spacing();

				BEGIN_SECTION("##nc_graph")
				{
					SETUP_SECTION;

					SECTION_ENTRY(
						TABLE_LABEL_TOOLTIP(
							T("dialog.settings.visual.counter.graph.show", "Show graph").c_str(),
							T("dialog.settings.visual.counter.graph.show.tooltip",
								"Draw the NPS/polyphony graph overlay. It follows the note counter's values, so the "
								"multiplier affects it too unless you turn that off in the Mod tab.").c_str()
						),
						ImGui::Checkbox("##showGraph", &config->graph.enabled);
					);

					SECTION_ENTRY(
						TABLE_LABEL_TOOLTIP(
							T("dialog.settings.visual.counter.graph.separate", "Separate lines").c_str(),
							T("dialog.settings.visual.counter.graph.separate.tooltip",
								"Draw NPS and polyphony as two stacked graphs - NPS on top, polyphony below - each "
								"scaling to its own data, instead of overlaying both on one shared axis.").c_str()
						),
						ImGui::Checkbox("##graphSeparate", &config->graph.separate);
					);

					SECTION_ENTRY(
						SECTION_LABEL(T("dialog.settings.visual.counter.graph.nps", "NPS color").c_str()),
						{
							ImVec4 npsColor = config->graph.npsColor;
							if (ImGui::ColorEdit3("##graphNpsColor", &npsColor.x))
								config->graph.npsColor = npsColor;
						}
					);

					SECTION_ENTRY(
						SECTION_LABEL(T("dialog.settings.visual.counter.graph.poly", "Polyphony color").c_str()),
						{
							ImVec4 polyColor = config->graph.polyColor;
							if (ImGui::ColorEdit3("##graphPolyColor", &polyColor.x))
								config->graph.polyColor = polyColor;
						}
					);

					SECTION_ENTRY(
						TABLE_LABEL_TOOLTIP(
							T("dialog.settings.visual.counter.graph.position", "Position").c_str(),
							T("dialog.settings.visual.counter.graph.position.tooltip", "Which side of the screen the graph hugs.").c_str()
						),
						{
							const NoteCounterAlignment graphAlignment = config->graph.alignment;

							if (ImGui::RadioButton((T("dialog.settings.visual.counter.graph.left", "Left") + "##graphAlign").c_str(), graphAlignment == NoteCounterAlignment::TopLeft))
								config->graph.alignment = NoteCounterAlignment::TopLeft;

							ImGui::SameLine();

							if (ImGui::RadioButton((T("dialog.settings.visual.counter.graph.center", "Center") + "##graphAlign").c_str(), graphAlignment == NoteCounterAlignment::TopCenter))
								config->graph.alignment = NoteCounterAlignment::TopCenter;

							ImGui::SameLine();

							if (ImGui::RadioButton((T("dialog.settings.visual.counter.graph.right", "Right") + "##graphAlign").c_str(), graphAlignment == NoteCounterAlignment::TopRight))
								config->graph.alignment = NoteCounterAlignment::TopRight;
						}
					);

					SECTION_ENTRY(
						TABLE_LABEL_TOOLTIP(
							T("dialog.settings.visual.counter.graph.seconds", "Seconds shown").c_str(),
							T("dialog.settings.visual.counter.graph.seconds.tooltip", "How much history stays on screen before it scrolls off.").c_str()
						),
						{
							ImGui::SetNextItemWidth(-1.0f);
							ImGui::SliderFloat("##graphWindow", &config->graph.windowSeconds, 1.0f, 60.0f, "%.1f s");
						}
					);

					SECTION_ENTRY(
						TABLE_LABEL_TOOLTIP(
							T("dialog.settings.visual.counter.graph.zoommin", "Zoom-out min").c_str(),
							T("dialog.settings.visual.counter.graph.zoommin.tooltip",
								"How quickly the y-axis comes back down when a peak scrolls off the left edge, for a "
								"short graph. A taller graph takes longer, up to the max below.").c_str()
						),
						{
							ImGui::SetNextItemWidth(-1.0f);
							if (ImGui::SliderFloat("##graphZoomOutMin", &config->graph.zoomOutMinSeconds, 0.1f, 10.0f, "%.2f s"))
								if (config->graph.zoomOutMaxSeconds < config->graph.zoomOutMinSeconds)
									config->graph.zoomOutMaxSeconds = config->graph.zoomOutMinSeconds;
						}
					);

					SECTION_ENTRY(
						TABLE_LABEL_TOOLTIP(
							T("dialog.settings.visual.counter.graph.zoommax", "Zoom-out max").c_str(),
							T("dialog.settings.visual.counter.graph.zoommax.tooltip", "How slowly the y-axis comes back down for a very tall graph.").c_str()
						),
						{
							ImGui::SetNextItemWidth(-1.0f);
							if (ImGui::SliderFloat("##graphZoomOutMax", &config->graph.zoomOutMaxSeconds, 0.1f, 10.0f, "%.2f s"))
								if (config->graph.zoomOutMinSeconds > config->graph.zoomOutMaxSeconds)
									config->graph.zoomOutMinSeconds = config->graph.zoomOutMaxSeconds;
						}
					);

					SECTION_ENTRY(
						SECTION_LABEL(T("dialog.settings.visual.counter.graph.width", "Width").c_str()),
						{
							ImGui::SetNextItemWidth(-1.0f);
							ImGui::SliderFloat("##graphWidth", &config->graph.widthFraction, 0.1f, 1.0f, "%.2f of screen");
						}
					);

					SECTION_ENTRY(
						SECTION_LABEL(T("dialog.settings.visual.counter.graph.height", "Height").c_str()),
						{
							ImGui::SetNextItemWidth(-1.0f);
							ImGui::SliderFloat("##graphHeight", &config->graph.heightFraction, 0.1f, 1.0f, "%.2f of screen");
						}
					);

					END_SECTION;
				}

				break;
			}
			}
		});
}

void SettingsDialog::DrawAudioTab()
{
	MIDIAudio* midiAudio = app->GetMIDIAudio();
	Localization* localization = app->GetLocalization();
	auto T = [&](const char* key, const char* fallback) { return localization->Get(key, fallback); };

	// ImGui::Text("Audio Engine");
	BEGIN_SECTION("##audioEngine")
	{
		SETUP_SECTION;

		SECTION_ENTRY(
			TABLE_LABEL_TOOLTIP(
				T("dialog.settings.audio.engine", "Audio engine").c_str(),
				T("dialog.settings.audio.engine.tooltip",
					"Prerendered renders the song ahead of playback; Maestro synthesises its notes live "
					"inside Comet.").c_str()
			),
			{
				AudioEngineList& engineList = midiAudio->GetEngineList();
				const AudioEngineType current = midiAudio->GetCurrentEngineType();

				// A plain ImGui::Combo rather than a hand-written popup: the engines are swapped once
				// the combo has closed, so nothing here can end the popup's window mid-frame.
				std::vector<std::string> labels;
				std::vector<AudioEngineType> engineTypes;
				int selected = 0;

				for (size_t i = 0; i < engineList.size(); i++)
				{
					AudioEngine* engine = engineList[i].get();
					if (engine == nullptr)
						continue;

					if ((AudioEngineType)i == current)
						selected = (int)labels.size();

					labels.push_back(engine->GetName());
					engineTypes.push_back((AudioEngineType)i);
				}

				std::vector<const char*> items;
				items.reserve(labels.size());
				for (const std::string& label : labels)
					items.push_back(label.c_str());

				if (!items.empty())
				{
					ImGui::SetNextItemWidth(-1.0f);
					if (ImGui::Combo("##midiOut", &selected, items.data(), (int)items.size()))
					{
						const AudioEngineType type = engineTypes[(size_t)selected];
						if (type != current)
							midiAudio->SwitchEngine(type);
					}
				}
			}
		);

		END_SECTION;
	}
	
	if (ImGui::CollapsingHeader(T("dialog.settings.audio.settings", "Engine Settings").c_str(), ImGuiTreeNodeFlags_DefaultOpen))
	{
		midiAudio->GetCurrentEngine()->RenderSettings();
	}
}

void SettingsDialog::DrawMIDITab()
{
	auto* config = app->GetConfig();
	Localization* localization = app->GetLocalization();
	auto T = [&](const char* key, const char* fallback) { return localization->Get(key, fallback); };

	BEGIN_SECTION("##midiSettings")
	{
		SETUP_SECTION;

		SECTION_ENTRY(
			SECTION_LABEL(T("dialog.settings.midi.threads", "MIDI loading threads").c_str()),
			{
				if (ImGui::RadioButton(T("dialog.settings.midi.threads.0", "Single-threaded").c_str(), !config->midi.multithreadedLoading))
					config->midi.multithreadedLoading = false;

				if (ImGui::RadioButton(T("dialog.settings.midi.threads.1", "Multi-threaded").c_str(), config->midi.multithreadedLoading))
					config->midi.multithreadedLoading = true;
			}
		);

		SECTION_ENTRY(
			SECTION_LABEL(T("dialog.settings.midi.time", "Time-based loading").c_str()),
			{ ImGui::Checkbox("##timebasedLoading", &config->midi.timeBasedLoading); }
		);

		SECTION_ENTRY(
			TABLE_LABEL_TOOLTIP(
				T("dialog.settings.midi.dedupe", "Deduplicate layers and tracks").c_str(),
				T("dialog.settings.midi.dedupe.tooltip",
					"Repeated layers and repeated tracks are decoded once while every represented note is "
					"still loaded, so the song is unchanged and large layered files open faster.").c_str()
			),
			{ ImGui::Checkbox("##deduplicateLayers", &config->midi.deduplicateLayers); }
		);

		SECTION_ENTRY(
			TABLE_LABEL_TOOLTIP(
				T("dialog.settings.midi.file", "MIDI file").c_str(),
				T("dialog.settings.midi.file.tooltip",
					"The song that is drawn, played and listened to. Open it here or from File > Open.").c_str()
			),
			{
				const std::string& midiPath = app->GetLoadedMIDIPath();
				ImGui::TextWrapped("%s", midiPath.empty() ? T("dialog.settings.midi.file.none", "(none)").c_str() : midiPath.c_str());
				if (ImGui::Button(T("dialog.settings.midi.file.open", "Open...").c_str()))
					app->GetMainWindow()->OpenMIDIDialog();
			}
		);

		SECTION_ENTRY(
			TABLE_LABEL_TOOLTIP(
				T("dialog.settings.midi.remember", "Remember settings per file").c_str(),
				T("dialog.settings.midi.remember.tooltip",
					"When enabled, the renderer options and key range are stored for the current MIDI and "
					"restored the next time that exact path is opened. Off by default.").c_str()
			),
			{
				ImGui::Checkbox("##rememberFilePresets", &config->rememberFilePresets);
			}
		);

		SECTION_ENTRY(
			TABLE_LABEL_TOOLTIP(
				T("dialog.settings.midi.chart", "CJCMCG note source").c_str(),
				T("dialog.settings.midi.chart.tooltip",
					"An optional .CJCMCG chart. When loaded, the note counter and the graph count this chart's "
					"note timeline instead of the MIDI's notes, while the MIDI keeps being drawn and played.").c_str()
			),
			{
				const std::string& chartPath = app->GetCounterSourcePath();
				ImGui::TextWrapped("%s", chartPath.empty() ? T("dialog.settings.midi.chart.none", "(none - counter follows the MIDI)").c_str() : chartPath.c_str());

				if (ImGui::Button(T("widget.file.browse", "Browse...").c_str()))
				{
					std::string path;
					if (Utils::ChooseFile(path, "cjcmcg"))
						app->LoadCounterSource(path.c_str());
				}

				ImGui::SameLine();
				ImGui::BeginDisabled(chartPath.empty());
				if (ImGui::Button(T("dialog.settings.midi.chart.clear", "Clear").c_str()))
					app->ClearCounterSource();
				ImGui::EndDisabled();

				const CJCMCGChart* chart = app->GetCounterChart();
				if (chart != nullptr)
					ImGui::TextDisabled(T("dialog.settings.midi.chart.stats", "%s notes over %s ticks").c_str(),
						Utils::FormatWithCommas(chart->totalNotes).c_str(),
						Utils::FormatWithCommas((unsigned long long)chart->tickCount).c_str());
			}
		);

		END_SECTION;
	}
}

void SettingsDialog::DrawModTab()
{
	MIDIPlayerConfig* config = app->GetConfig();
	Localization* localization = app->GetLocalization();
	auto T = [&](const char* key, const char* fallback) { return localization->Get(key, fallback); };

	MIDISequence* seq = app->GetRendererSequence();
	const uint64_t totalNotes = seq != nullptr ? (uint64_t)std::max<long long>(0LL, seq->GetNotes()) : 0;
	const uint64_t melody = config->multiplier.melodyNotes;

	// Per-track note totals back the track list below and every projection in this tab. Counting
	// them walks all the note data, so they are cached until a different MIDI is loaded.
	const std::vector<uint64_t>& trackTotals = TrackNoteTotals(seq);

	// Notes kept out of the multiplication by the per-track selection.
	uint64_t excludedNotes = 0;
	for (uint16_t track : config->multiplier.unmultipliedTracks)
	{
		if (track < trackTotals.size())
			excludedNotes += trackTotals[track];
	}

	// Only the notes that are neither left out nor part of the melody get multiplied.
	const uint64_t appliedNotes = totalNotes > excludedNotes ? totalNotes - excludedNotes : 0;
	const uint64_t farmingNotes = appliedNotes > melody ? appliedNotes - melody : 0;

	if (ImGui::BeginChild("##modScroll", ImVec2(0, 400), true, ImGuiWindowFlags_HorizontalScrollbar))
	{
		if (ImGui::IsWindowAppearing())
		{
			multiplierInputActive = false; // re-sync the custom field when the tab is reopened
			multiplierTargetActive = false;
		}

		ImGui::TextWrapped("%s", T("dialog.settings.mod.intro",
			"The note multiplier inflates the numbers shown by the note counter overlay. "
			"Actual notes, rendering and audio are left untouched - this is purely cosmetic.").c_str());
		ImGui::Spacing();
		ImGui::TextDisabled("%s", T("dialog.settings.mod.formula", "displayed = (notes - melody) x multiplier + melody").c_str());

		ImGui::Spacing();
		ImGui::Separator();
		ImGui::Spacing();

		BEGIN_SECTION("##multiplierSettings")
		{
			SETUP_SECTION;

			SECTION_ENTRY(
				TABLE_LABEL_TOOLTIP(
					T("dialog.settings.mod.enable", "Enable multiplier").c_str(),
					T("dialog.settings.mod.enable.tooltip", "When disabled, the counter shows the real note, NPS and polyphony values.").c_str()
				),
				ImGui::Checkbox("##multiplierEnabled", &config->multiplier.enabled);
			);

			SECTION_ENTRY(
				TABLE_LABEL_TOOLTIP(
					T("dialog.settings.mod.factor", "Multiplier").c_str(),
					T("dialog.settings.mod.factor.tooltip", "Decimal factor applied to every note past the melody. Very large values (a googol and beyond) are supported.").c_str()
				),
				{
					if (!multiplierInputActive)
						std::snprintf(multiplierInput, sizeof(multiplierInput), "%s", config->multiplier.value.c_str());

					// AutoSelectAll so the first keystroke replaces the value that is already in the box.
					// Without it the digits are merely inserted into it, which is how a two-digit edit can
					// turn a 13-digit multiplier into a 300-digit one.
					ImGui::SetNextItemWidth(-1.0f);
					if (ImGui::InputText(
						"##customMultiplier",
						multiplierInput,
						sizeof(multiplierInput),
						ImGuiInputTextFlags_CharsDecimal | ImGuiInputTextFlags_AutoSelectAll))
					{
						const std::string typed = Utils::NormalizeDecimalDigits(multiplierInput);
						if (typed.size() <= MAX_COUNTER_DIGITS)
							config->multiplier.value = typed;
					}

					multiplierInputActive = ImGui::IsItemActive();
				}
			);

			SECTION_ENTRY(
				TABLE_LABEL_TOOLTIP(
					T("dialog.settings.mod.target", "Target note count").c_str(),
					T("dialog.settings.mod.target.tooltip", "Type the count you want the counter to reach. The multiplier above is solved for the currently loaded MIDI (rounded to the nearest whole factor).").c_str()
				),
				{
					// While the box isn't being edited it mirrors the count the current multiplier projects,
					// so it doubles as a preview of where the counter is heading.
					if (!multiplierTargetActive && totalNotes > 0)
					{
						const std::string projected = config->multiplier.enabled
							? NoteMultiplier::CountDigits(config, totalNotes, excludedNotes)
							: std::to_string(totalNotes);
						std::snprintf(multiplierTargetInput, sizeof(multiplierTargetInput), "%s", projected.c_str());
					}

					ImGui::BeginDisabled(farmingNotes == 0);

					// AutoSelectAll matters here: the box is pre-filled with a count that can be hundreds of
					// digits long, so without it typing a target only inserts those digits into the number
					// already sitting there (a 93,000,000 target once became a 306-digit multiplier that way).
					ImGui::SetNextItemWidth(-1.0f);
					if (ImGui::InputTextWithHint(
						"##targetCount",
						T("dialog.settings.mod.target.hint", "e.g. 93000000").c_str(),
						multiplierTargetInput,
						sizeof(multiplierTargetInput),
						ImGuiInputTextFlags_CharsDecimal | ImGuiInputTextFlags_AutoSelectAll))
					{
						const std::string target = ParseCount(multiplierTargetInput);

						if (target.empty())
						{
							// Box cleared: leave the multiplier alone until there is a target to solve for.
						}
						else if (target.size() > MAX_COUNTER_DIGITS)
						{
							// Refuse rather than solve for a count the counter could never display.
						}
						else
						{
							// displayed = (applied - melody) x multiplier + melody + excluded, so the factor that
							// reaches the typed target is (target - melody - excluded) / (applied - melody),
							// rounded to nearest.
							const std::string numerator = Utils::BigSubU64(Utils::BigSubU64(target, melody), excludedNotes);

							if (Utils::BigDivU64(numerator, farmingNotes, nullptr) == "0")
							{
								// The song is already at (or past) the target, so 1x is as low as it goes.
								config->multiplier.value = "1";
							}
							else
							{
								uint64_t remainder = 0;
								std::string factor = Utils::BigDivU64(numerator, farmingNotes, &remainder);
								if (remainder * 2 >= farmingNotes)
									factor = Utils::BigMulAddU64(factor, 1, 1);

								config->multiplier.value = factor;
								config->multiplier.enabled = factor != "1";
							}
						}
					}

					multiplierTargetActive = ImGui::IsItemActive();

					ImGui::EndDisabled();

					// Spell the solved multiplier out, so a surprise factor is obvious here instead of only
					// showing up as an unreadable number in the counter overlay.
					if (farmingNotes > 0)
					{
						const std::string target = ParseCount(multiplierTargetInput);
						const std::string reaches = config->multiplier.enabled
							? NoteMultiplier::CountDigits(config, totalNotes, excludedNotes)
							: std::to_string(totalNotes);

						// The box normally mirrors the projected count, and a projection is allowed to be huge;
					// only complain about text the user actually put there.
					const bool mirrorsProjection = multiplierTargetInput == reaches;

						if (!mirrorsProjection && target.size() > MAX_COUNTER_DIGITS)
						{
							ImGui::TextColored(WARNING_COLOR, T("dialog.settings.mod.target.toomany",
								"Too many digits - the counter can't reach past %zu.").c_str(), MAX_COUNTER_DIGITS);
						}
						else if (!mirrorsProjection && !target.empty() && Utils::BigDivU64(Utils::BigSubU64(target, melody), farmingNotes, nullptr) == "0")
						{
							if (excludedNotes > 0)
								ImGui::TextColored(WARNING_COLOR, T("dialog.settings.mod.target.tooexcluded",
									"%s of this MIDI's %s notes are left out of the multiplier, so that target is too low.").c_str(),
									Utils::FormatWithCommas(excludedNotes).c_str(), Utils::FormatWithCommas(totalNotes).c_str());
							else
								ImGui::TextColored(WARNING_COLOR, T("dialog.settings.mod.target.already",
									"This MIDI already has %s notes, so 1x is as close as it gets.").c_str(), Utils::FormatWithCommas(totalNotes).c_str());
						}
						else
						{
							ImGui::TextDisabled(
								T("dialog.settings.mod.target.result", "Multiplier %s  ->  counter reaches %s").c_str(),
								PrettyDigits(config->multiplier.value).c_str(),
								PrettyDigits(reaches).c_str()
							);
						}
					}
					else if (totalNotes > 0)
					{
						ImGui::TextDisabled("%s", T("dialog.settings.mod.target.nothing", "Nothing to multiply: the tracks you kept are all within the melody.").c_str());
					}
				}
			);

			SECTION_ENTRY(
				TABLE_LABEL_TOOLTIP(
					T("dialog.settings.mod.melody", "Melody notes").c_str(),
					T("dialog.settings.mod.melody.tooltip", "Leading notes that are NOT multiplied. NPS and polyphony also stay realistic while these are playing; only the farming notes (total - melody) get multiplied.").c_str()
				),
				{
					int melodyValue = (int)config->multiplier.melodyNotes;
					ImGui::SetNextItemWidth(-1.0f);
					if (ImGui::InputInt("##melodyNotes", &melodyValue))
						config->multiplier.melodyNotes = (uint64_t)std::max(0, melodyValue);
				}
			);

			SECTION_ENTRY(
				TABLE_LABEL_TOOLTIP(
					T("dialog.settings.mod.threshold", "NPS/Poly boost threshold").c_str(),
					T("dialog.settings.mod.threshold.tooltip", "After the melody has finished, only boost NPS and polyphony once they climb above this value (farming detected). 0 = always boost, whatever the note count. Notes from tracks you unticked below are never boosted, however high the rates get.").c_str()
				),
				{
					int threshold = (int)config->multiplier.npsPolyBoostThreshold;
					ImGui::SetNextItemWidth(-1.0f);
					if (ImGui::InputInt("##npsPolyBoostThreshold", &threshold))
						config->multiplier.npsPolyBoostThreshold = (uint64_t)std::max(0, threshold);
				}
			);

			SECTION_ENTRY(
				TABLE_LABEL_TOOLTIP(
					T("dialog.settings.mod.multiplygraph", "Multiply graph").c_str(),
					T("dialog.settings.mod.multiplygraph.tooltip",
						"When on, the Graph overlay's NPS and polyphony lines are inflated by the multiplier too, "
						"so the graph matches the counter. Turn it off to keep the graph showing the real rates "
						"while the counter keeps farming.").c_str()
				),
				ImGui::Checkbox("##multiplyGraph", &config->multiplier.multiplyGraph);
			);

			END_SECTION;
		}

		ImGui::Spacing();
		SECTION_HEADER(T("dialog.settings.mod.tracks", "Tracks the multiplier applies to").c_str());

		if (seq == nullptr || trackTotals.empty())
		{
			ImGui::TextDisabled("%s", T("dialog.settings.mod.tracks.empty", "Load a MIDI to choose which tracks get multiplied.").c_str());
		}
		else
		{
			ImGui::TextWrapped("%s", T("dialog.settings.mod.tracks.help",
				"Untick a track and its notes are added back at 1x in every row - notes, NPS and "
				"polyphony - so a melody or a solo can stay realistic while the rest of the song runs away.").c_str());
			ImGui::Spacing();

			const std::size_t multipliedTracks = trackTotals.size() - std::min(trackTotals.size(), config->multiplier.unmultipliedTracks.size());
			ImGui::Text(T("dialog.settings.mod.tracks.count", "Multiplied: %zu/%zu tracks").c_str(), multipliedTracks, trackTotals.size());

			if (ImGui::SmallButton(T("dialog.settings.mod.tracks.all", "Multiply all").c_str()))
				config->multiplier.unmultipliedTracks.clear();

			ImGui::SameLine();

			if (ImGui::SmallButton(T("dialog.settings.mod.tracks.none", "Multiply none").c_str()))
			{
				config->multiplier.unmultipliedTracks.clear();
				for (std::size_t track = 0; track < trackTotals.size(); track++)
					config->multiplier.unmultipliedTracks.push_back((uint16_t)track);
			}

			ImGui::Spacing();

			BEGIN_SECTION("##multiplierTracks")
			{
				SETUP_SECTION;

				for (std::size_t track = 0; track < trackTotals.size(); track++)
				{
					const uint16_t trackIndex = (uint16_t)track;
					bool multiplied = config->multiplier.IsTrackMultiplied(trackIndex);

					const std::string name = seq != nullptr && track < seq->noteTrackNames.size()
						? seq->noteTrackNames[track]
						: std::string();

					const std::string label = TrackLabel(T("dialog.settings.mod.track", "Track"), track, name);
					const std::string checkboxId = "##multiplyTrack" + std::to_string(track);

					SECTION_ENTRY(
						SECTION_LABEL(label.c_str()),
						{
							if (ImGui::Checkbox(checkboxId.c_str(), &multiplied))
								config->multiplier.SetTrackMultiplied(trackIndex, multiplied);

							ImGui::SameLine();
							ImGui::TextDisabled(T("dialog.settings.mod.track.notes", "%s notes").c_str(), Utils::FormatWithCommas(trackTotals[track]).c_str());
						}
					);
				}

				END_SECTION;
			}
		}

		ImGui::Spacing();
		SECTION_HEADER(T("dialog.settings.mod.presets", "Multiplier presets").c_str());

		ImGui::Checkbox(T("dialog.settings.mod.presets.randomise", "Randomise preset values").c_str(), &config->multiplier.randomizePresets);
		ImGui::SetItemTooltip("%s", T("dialog.settings.mod.presets.randomise.tooltip",
			"Clicking a preset then hands back a random number of that size instead of a round 1 "
			"followed by zeros, so the counter reads like a real note count. Click a preset again to "
			"re-roll it.").c_str());

		ImGui::SameLine();

		if (ImGui::SmallButton(T("dialog.settings.mod.presets.reroll", "Re-roll").c_str()))
		{
			// Re-rolling keeps the current size, so the matching preset doesn't have to be hunted for.
			config->multiplier.value = Utils::RandomDecimalDigits(SignificantDigits(config->multiplier.value));
			config->multiplier.enabled = true;
		}
		ImGui::SetItemTooltip("%s", T("dialog.settings.mod.presets.reroll.tooltip", "Replace the multiplier with a fresh random number of the same size.").c_str());

		ImGui::Spacing();

		struct Preset { const char* key; const char* name; std::string digits; bool randomizable; };
		static const Preset presets[] = {
			{ "dialog.settings.mod.preset.65522",     "65,522",              "65522",   true },
			{ "dialog.settings.mod.preset.million",   "1 million",           Pow10(6),  true },
			{ "dialog.settings.mod.preset.trillion",  "1 trillion",          Pow10(12), true },
			{ "dialog.settings.mod.preset.e20",       "10^20",               Pow10(20), true },
			{ "dialog.settings.mod.preset.e50",       "10^50",               Pow10(50), true },
			{ "dialog.settings.mod.preset.googol",    "googol (10^100)",     Pow10(100), true },
			{ "dialog.settings.mod.preset.centillion", "centillion (10^303)", Pow10(303), true },
			// Randomising the off switch would defeat the point of it.
			{ "dialog.settings.mod.preset.disabled",  "Disabled (1)",        "1",        false },
		};

		for (const Preset& preset : presets)
		{
			const bool randomize = config->multiplier.randomizePresets && preset.randomizable;

			// A randomised value can't be matched exactly, so while randomising the preset whose size
			// the multiplier currently has stays highlighted.
			const bool isSelected = randomize
				? config->multiplier.value.size() == preset.digits.size()
				: config->multiplier.value == preset.digits;

			std::string label = T(preset.key, preset.name);
			if (totalNotes > 0)
			{
				// Preview the size that is actually in the box when this is the selected one.
				const std::string shown = randomize && isSelected ? config->multiplier.value : preset.digits;
				const std::string projected = NoteMultiplier::CountDigitsWith(totalNotes, shown, melody, excludedNotes);
				const std::string pretty = projected.size() > 7
					? Utils::AbbreviateBigNumber(projected)
					: Utils::FormatWithCommas(projected);

				label += "     -> " + pretty;
			}

			if (ImGui::Selectable(label.c_str(), isSelected))
			{
				const std::string chosen = randomize
					? Utils::RandomDecimalDigits(preset.digits.size())
					: preset.digits;

				config->multiplier.value = chosen;
				config->multiplier.enabled = chosen != "1";
			}
		}

		ImGui::Spacing();
		ImGui::Separator();
		ImGui::Spacing();

		if (totalNotes > 0)
		{
			const std::string digits = NoteMultiplier::CountDigits(config, totalNotes, excludedNotes);
			ImGui::Text(T("dialog.settings.mod.summary.loaded", "Loaded MIDI: %s notes").c_str(), Utils::FormatWithCommas(totalNotes).c_str());
			ImGui::Text(T("dialog.settings.mod.summary.show", "Counter will show: %s").c_str(), Utils::FormatWithCommas(digits).c_str());
			ImGui::TextDisabled("(~%s)", Utils::AbbreviateBigNumber(digits).c_str());

			if (excludedNotes > 0)
				ImGui::TextDisabled(T("dialog.settings.mod.summary.excluded", "%s of those notes are left out of the multiplier.").c_str(), Utils::FormatWithCommas(excludedNotes).c_str());
		}
		else
		{
			ImGui::TextDisabled("%s", T("dialog.settings.mod.summary.empty", "Load a MIDI to preview the resulting note count.").c_str());
		}
		ImGui::Spacing();

		Comet::UI::Layout::ForumLayout introCardLayout("##introCard", 160.0f);
		introCardLayout.AddHeader(T("dialog.settings.mod.introcard", "Intro card").c_str());

		introCardLayout.AddField("introEnabled", T("dialog.settings.mod.introcard.enabled", "Enabled").c_str(),
			[&] { ImGui::Checkbox("##introEnabled", &config->introCard.enabled); });

		introCardLayout.AddField("introPreview", T("dialog.settings.mod.introcard.preview", "Show in preview").c_str(),
			[&] { ImGui::Checkbox("##introPreview", &config->introCard.showInPreview); });

		if (Comet::UI::Layout::SliderFloatField(introCardLayout, "introDuration",
			T("dialog.settings.mod.introcard.duration", "Duration").c_str(),
			T("dialog.settings.mod.introcard.duration.tooltip", "Nominal card length.").c_str(),
			config->introCard.duration, 1.0f, 10.0f))
			config->introCard.duration = std::clamp(config->introCard.duration, 1.0f, 10.0f);

		introCardLayout.AddField("introAccent", T("dialog.settings.mod.introcard.accent", "Accent").c_str(),
			[&] { ImGui::ColorEdit4("##introAccent", (float*)&config->introCard.accent,
				ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_AlphaBar); });

		introCardLayout.AddField("introArtwork", T("dialog.settings.mod.introcard.artwork", "Artwork").c_str(),
			[&]
			{
				char path[512];
				std::snprintf(path, sizeof(path), "%s", config->introCard.artworkPath.c_str());
				if (ImGui::InputText("##introArtwork", path, sizeof(path)))
					config->introCard.artworkPath = path;

				ImGui::SameLine();
				if (ImGui::SmallButton(T("dialog.settings.mod.introcard.clear", "Clear").c_str()))
					config->introCard.artworkPath.clear();
			});

		ImGui::TextDisabled("%s", T("dialog.settings.mod.introcard.artwork.hint", "Artwork is drawn faintly behind the card text (PNG/JPG).").c_str());
	}
	ImGui::EndChild();
}

const std::vector<uint64_t>& SettingsDialog::TrackNoteTotals(const MIDISequence* sequence)
{
	if (sequence == trackTotalsSequence)
		return trackNoteTotals;

	trackTotalsSequence = sequence;
	trackNoteTotals.clear();

	if (sequence == nullptr)
		return trackNoteTotals;

	// Every note carries its track index, so one pass over the per-key lists is enough.
	trackNoteTotals.assign(sequence->noteTrackCount, 0);

	const auto& noteLists = sequence->mergedNotes.empty() ? sequence->trackNotes : sequence->mergedNotes;
	for (const NoteSequence& notes : noteLists)
	{
		const std::size_t count = notes.Size();
		for (std::size_t i = 0; i < count; i++)
		{
			const uint16_t track = notes.GetTrack(i);
			if (track < trackNoteTotals.size())
				trackNoteTotals[track]++;
		}
	}

	return trackNoteTotals;
}