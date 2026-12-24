#include "HelpDialog.h"
#include "App/MIDIApp.h"
#include "App/Dialog/VersionHistory.h"
#include "App/Localization/Localization.h"
#include "Utils.h"
#include "Comet.h"
#include "imgui.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <string>
#include <vector>

namespace
{
	struct HelpTopic
	{
		const char* id;
		const char* group;
		const char* title;
		// Plain words from the page, so the search box can find a topic by its content.
		const char* searchText;
	};

	const HelpTopic kHelpTopics[] = {
		{ "about", "Getting started", "About Comet",
			"Comet Systematics MOD version copyright licence license author ponluxime free to use share change "
			"Don't Be a Dick Public License DBAD source code GitHub problem reports new versions update Discord "
			"Ko-fi support coffee commits MIDI player video renderer" },
		{ "welcome", "Getting started", "Welcome",
			"start first time open MIDI drag drop file play pause seek navigation bar settings options theme "
			"load report diagnose recent files archive" },
		{ "whatsnew", "Getting started", "What's new",
			"update log version history changelog release notes what changed added removed fixed new features "
			"version list 2.0" },
		{ "settings", "Getting started", "Settings",
			"options preferences app visual audio midi mod language vsync fps limit theme navigation config.yml "
			"apply close save window title bar" },
		{ "files", "Playing", "Opening files",
			"open midi midi kar archive 7z zip rar r00 tar gz bz2 xz zst lz4 001 split parts cab drag drop hot reload "
			"recent files command line argument entry picker choose song" },
		{ "playback", "Playing", "Playback and shortcuts",
			"keyboard shortcuts space pause resume seek left right arrow comma period tick step fullscreen alt enter "
			"escape cancel render navigation bar speed note size time slider load report copy diagnose show counter" },
		{ "renderers", "Features", "Renderers",
			"piano from above synthesia textured enhanced graphics miditrail channels velocities counter only "
			"renderer visual settings resource pack palette" },
		{ "counter", "Features", "Note counter and graph",
			"counter overlay stats statistics nps polyphony tick time bpm notes font alignment scale blur behind "
			"graph history seconds width height zoom colors colours style ultralight miditrail fields show hide" },
		{ "mod", "Features", "MOD tab",
			"multiplier note farming melody target count preset million trillion googol randomise track weights "
			"threshold boost multiply graph counter source cjcmcg chart stretch" },
		{ "largefiles", "Features", "Large MIDI files",
			"big black midi huge repeats repeated tracks dedupe fast dedupe streaming multithreaded single thread "
			"time based loading memory RAM archive layers merged load report parse decompress" },
		{ "rendering", "Features", "Rendering video",
			"render video FFmpeg MP4 MOV AVI GPU encoding codec preset bitrate CRF resolution framerate fps audio "
			"watermark render range transparency mask batch headless command line --render --fps --size" },
		{ "themes", "Features", "Themes",
			"theme themes dark light colours colors ui appearance palette folder reload theme list title bar "
			"Comet light Comet dark assets themes" },
		{ "troubleshooting", "Help", "Troubleshooting",
			"problem bug report crash error audio engine soundfont OmniMIDI prerendered update failed diagnose "
			"load report Discord GitHub issues copy clipboard logs" },
	};

	constexpr size_t kHelpTopicCount = sizeof(kHelpTopics) / sizeof(kHelpTopics[0]);

	std::string ToLowerAscii(const std::string& text)
	{
		std::string out = text;
		for (char& c : out)
			c = (char)std::tolower((unsigned char)c);
		return out;
	}

	bool MatchesSearch(const HelpTopic& topic, const std::vector<std::string>& words)
	{
		if (words.empty()) return true;

		const std::string haystack = ToLowerAscii(std::string(topic.group) + " " + topic.title + " " +
			topic.searchText);
		for (const std::string& word : words)
		{
			if (haystack.find(word) == std::string::npos)
				return false;
		}
		return true;
	}

	std::vector<const HelpTopic*> FilterTopics(const char* query)
	{
		std::vector<std::string> words;
		std::string current;
		for (const char* p = query; p && *p; ++p)
		{
			if (std::isspace((unsigned char)*p))
			{
				if (!current.empty()) { words.push_back(current); current.clear(); }
			}
			else
			{
				current.push_back((char)std::tolower((unsigned char)*p));
			}
		}
		if (!current.empty()) words.push_back(current);

		std::vector<const HelpTopic*> result;
		for (size_t i = 0; i < kHelpTopicCount; ++i)
		{
			if (MatchesSearch(kHelpTopics[i], words))
				result.push_back(&kHelpTopics[i]);
		}
		return result;
	}

	bool IsKnownTopic(const std::string& id)
	{
		for (size_t i = 0; i < kHelpTopicCount; ++i)
			if (id == kHelpTopics[i].id) return true;
		return false;
	}

	void Heading(const char* text)
	{
		ImGui::Spacing();
		ImGui::SetWindowFontScale(1.6f);
		ImGui::TextUnformatted(text);
		ImGui::SetWindowFontScale(1.0f);
		ImGui::Separator();
		ImGui::Spacing();
	}

	void SubHeading(const char* text)
	{
		ImGui::Spacing();
		ImGui::SetWindowFontScale(1.15f);
		ImGui::TextUnformatted(text);
		ImGui::SetWindowFontScale(1.0f);
		ImGui::Spacing();
	}

	void Paragraph(const char* text)
	{
		ImGui::TextWrapped("%s", text);
		ImGui::Spacing();
	}

	void Bullet(const char* text)
	{
		ImGui::Bullet();
		ImGui::SameLine();
		ImGui::TextWrapped("%s", text);
	}

	void HelpLink(const char* label, const char* url)
	{
		const ImVec4 linkColor = ImGui::GetStyleColorVec4(ImGuiCol_CheckMark);
		ImGui::PushStyleColor(ImGuiCol_Text, linkColor);
		ImGui::TextUnformatted(label);
		ImGui::PopStyleColor();

		const bool hovered = ImGui::IsItemHovered();
		if (hovered)
		{
			ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
			const ImVec2 min = ImGui::GetItemRectMin();
			const ImVec2 max = ImGui::GetItemRectMax();
			ImGui::GetWindowDrawList()->AddLine(ImVec2(min.x, max.y), ImVec2(max.x, max.y),
				ImGui::GetColorU32(ImGuiCol_CheckMark));
		}
		if (ImGui::IsItemClicked())
			Utils::OpenURL(url);
		if (hovered)
			ImGui::SetTooltip("%s", url);
	}

	void KeyRow(const char* keys, const char* action)
	{
		const ImVec4 accent = ImGui::GetStyleColorVec4(ImGuiCol_CheckMark);
		ImGui::Bullet();
		ImGui::SameLine();
		ImGui::TextColored(accent, "%s", keys);
		ImGui::SameLine();
		ImGui::TextWrapped("- %s", action);
	}

	void DrawAboutPage(MIDIApp* app)
	{
		const ImVec4 accent = ImGui::GetStyleColorVec4(ImGuiCol_CheckMark);

		// Wordmark banner built from Comet's own colours and logo, not a copy of another app.
		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(18.0f, 14.0f));
		ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(accent.x, accent.y, accent.z, 0.14f));
		if (ImGui::BeginChild("##aboutBanner", ImVec2(0.0f, 132.0f), ImGuiChildFlags_Borders,
			ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse))
		{
			const unsigned int logo = app ? app->GetIntroLogoTexture() : 0;
			if (logo != 0)
			{
				ImGui::Image((ImTextureID)(intptr_t)logo, ImVec2(84.0f, 84.0f));
				ImGui::SameLine();
			}

			ImGui::BeginGroup();
			ImGui::SetWindowFontScale(2.4f);
			ImGui::TextUnformatted("Comet");
			ImGui::SetWindowFontScale(1.15f);
			ImGui::TextUnformatted("Systematics MOD");
			ImGui::SetWindowFontScale(1.0f);
			ImGui::TextDisabled("MIDI player and video renderer");
			ImGui::EndGroup();
		}
		ImGui::EndChild();
		ImGui::PopStyleColor();
		ImGui::PopStyleVar();

		ImGui::Spacing();
		ImGui::Text("Version %s", COMET_VERSION);
		ImGui::Spacing();
		ImGui::TextWrapped("%s", "\xC2\xA9 2026 ponluxime");
		ImGui::Spacing();
		ImGui::TextWrapped("%s", "Free to use, share and change under the Don't Be a Dick Public License "
			"(DBAD). See LICENSE.txt for the full text.");
		ImGui::Spacing();
		ImGui::TextWrapped("%s", "New versions, the source code and problem reports:");
		HelpLink("https://github.com/systematicmidis/Comet-systematics-MOD",
			"https://github.com/systematicmidis/Comet-systematics-MOD");
		ImGui::Spacing();
		ImGui::TextWrapped("%s", "Comet can look for a new version by itself (Help > Check for updates). "
			"When one is found, a message shows the version and can open its GitHub release page.");
		ImGui::Spacing();
		ImGui::Separator();
		ImGui::Spacing();
		SubHeading("Links");
		HelpLink("Join our Discord server", "https://discord.gg/3QGMZuNpTf");
		HelpLink("Buy ponluxime a coffee (Ko-fi)", "https://ko-fi.com/ponluxime");
		ImGui::Spacing();
		ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
		ImGui::TextWrapped("%s", "Comet Systematics MOD is a modified build of Comet. It keeps the Comet UI, "
			"rendering and themes, and adds the MOD tools for very large MIDI files.");
		ImGui::PopStyleColor();
	}

	void DrawWelcomePage()
	{
		Heading("Welcome to Comet");
		Paragraph("Comet plays MIDI files and renders them to video. It is built for the awkward end of the "
			"format: black MIDIs with millions or billions of notes, layered files whose tracks repeat many "
			"times, and songs packed inside archives.");

		SubHeading("Open a song");
		Bullet("Drag a MIDI file onto the window, or use File > Open.");
		Bullet("Archives and compressed MIDIs open directly. Nothing is extracted to disk.");
		Bullet("Use File > Open recent to open a file you loaded before.");

		SubHeading("Play it");
		Bullet("Press Space to pause or resume. Use the arrow keys to seek, and < / > to step one tick.");
		Bullet("The navigation bar at the top has play, pause, stop, seek, note size, speed and a time slider.");

		SubHeading("Make it yours");
		Bullet("Options > Settings has all app, visual, audio, MIDI and MOD settings.");
		Bullet("Settings > App > Theme changes the look of Comet itself.");
		Bullet("File > Load report shows what the last load found. Use Copy to share it in a bug report.");

		ImGui::Spacing();
		Paragraph("Use the topic list on the left, or type words in the search box to find a page.");
	}

	void DrawWhatsNewPage(const std::string& intro)
	{
		Heading("What's new");
		Paragraph(intro.c_str());

		const ImVec4 accent = ImGui::GetStyleColorVec4(ImGuiCol_CheckMark);

		for (const CometVersionEntry& entry : GetCometVersionHistory())
		{
			ImGui::TextColored(accent, "%s", entry.version);
			ImGui::SameLine();
			ImGui::TextDisabled("%s", entry.date);

			for (const char* change : entry.changes)
				Bullet(change);

			ImGui::Spacing();
			ImGui::Separator();
			ImGui::Spacing();
		}
	}

	void DrawSettingsOverviewPage()
	{
		Heading("Settings");
		Paragraph("Open Options > Settings. Each tab holds one part of Comet. Changes apply at once, and "
			"the settings are saved when you press Apply & Close or close the window.");

		SubHeading("App");
		Bullet("General: language, VSync and FPS limit.");
		Bullet("Theme: pick a Comet UI theme, reload the theme list, or open the themes folder.");
		Bullet("Navigation: always hide the navigation bar, and the jump forward/backward step in seconds.");

		SubHeading("Visual");
		Bullet("Renderer: choose the note renderer and change its own settings.");
		Bullet("Note colors: use colors from the resource pack or a palette list, then loop or shuffle them.");
		Bullet("Counter & Stats: show, place and size the note counter, pick its font and colors, choose its "
			"fields, and set up the Graph overlay.");

		SubHeading("Audio");
		Bullet("Pick the audio engine and change its settings. The prerendered engine uses a soundfont; "
			"OmniMIDI uses the OmniMIDI driver on your PC.");

		SubHeading("MIDI");
		Bullet("Loading threads (single or multi-threaded), time-based loading, Fast DeDupe, and the "
			"optional .CJCMCG counter source.");

		SubHeading("MOD");
		Bullet("The note counter multiplier, presets, per-track weights, and the Graph overlay.");

		SubHeading("Where settings are kept");
		Paragraph("Comet writes config.yml beside Comet.exe when that folder is writable (the zip build). "
			"Otherwise it uses %APPDATA%\\Comet Systematics MOD\\config.yml, so an install under Program Files "
			"still saves without administrator rights.");
	}

	void DrawFilesPage()
	{
		Heading("Opening files");
		Paragraph("Use File > Open, drag a file onto the window, or pass a file path on the command line.");

		SubHeading("Supported files");
		Bullet("MIDI files: .mid, .midi and .kar.");
		Bullet("Archives and compressed files: 7z, zip, rar (including split .r00 parts), tar, gz, bz2, xz, "
			"zst, lz4 and split .001 parts, including nested layers.");
		Bullet("Comet reads the MIDI straight out of the archive. Nothing is extracted to disk.");

		SubHeading("Archives with more than one song");
		Paragraph("Comet lists the MIDI entries and asks which one you want. Pick a song and press Open.");

		SubHeading("Reload and hot reload");
		Bullet("File > Reload loads the current file again.");
		Bullet("When the loaded file changes on disk, Comet loads it again by itself, so you do not need "
			"to restart the app after editing a MIDI.");

		SubHeading("Recent files");
		Paragraph("File > Open recent keeps the last files that loaded correctly, newest first. "
			"Use Clear recent files to empty the list. The list is saved in config.yml.");
	}

	void DrawPlaybackPage()
	{
		Heading("Playback and shortcuts");

		SubHeading("Keyboard");
		KeyRow("Space", "pause or resume playback");
		KeyRow("Left / Right", "jump backward or forward by the step set in Settings > App > Navigation");
		KeyRow("< / >  (comma / period)", "step one MIDI tick backward or forward");
		KeyRow("Alt + Enter", "toggle fullscreen");
		KeyRow("Esc", "cancel a video render in progress (the video saved so far is kept)");

		SubHeading("Navigation bar");
		Bullet("Play, pause and stop buttons.");
		Bullet("Back and forward buttons jump by the number of seconds set in Settings > App > Navigation.");
		Bullet("Note size slider sets how far ahead notes are shown, from 48 to 7680 ticks.");
		Bullet("Playback speed slider runs from 0.01x to 3.00x and snaps back to 1.00x.");
		Bullet("Time slider seeks anywhere in the song.");

		SubHeading("Inspection tools");
		Bullet("File > Load report shows what the last load measured, with a Copy button for bug reports.");
		Bullet("File > Diagnose MIDI runs the built-in MIDI diagnoses on a file.");
		Bullet("View > Show note counter toggles the counter overlay.");
	}

	void DrawRenderersPage()
	{
		Heading("Renderers");
		Paragraph("Pick the renderer in Settings > Visual > Renderer. Its own settings are right below the "
			"renderer list. Renderer settings also apply to video renders.");

		SubHeading("Available renderers");
		Bullet("Piano From Above: notes fall onto a keyboard, seen from above.");
		Bullet("Synthesia: Synthesia-style falling notes and keyboard.");
		Bullet("Textured: textured notes and keyboard from a resource pack.");
		Bullet("Enhanced Graphics: the enhanced renderer with extra keyboard colour options.");
		Bullet("MIDITrail: MIDITrail-style falling notes.");
		Bullet("Channels: notes coloured by their MIDI channel.");
		Bullet("Velocities: note colours show note velocity.");
		Bullet("Counter Only: hides the notes and shows only the note counter.");

		SubHeading("Related options");
		Bullet("Note colors are set in Settings > Visual > Note colors, with palettes in colors/ and resource "
			"packs in assets/resourcepacks/.");
		Bullet("Settings > App > Theme changes the look of Comet's own UI, not the notes.");
	}

	void DrawCounterPage()
	{
		Heading("Note counter and graph");
		Paragraph("The note counter is the overlay with notes, NPS, polyphony and other fields. Turn it on or "
			"off with View > Show note counter or in Settings > Visual > Counter & Stats.");

		SubHeading("Appearance");
		Bullet("Show note counter and Show statistics switch the counter and the small FPS/buffer readout.");
		Bullet("Scale changes the size; Alignment places the panel in a corner (Top Center needs the "
			"MIDITrail counter style); Blur behind blurs the scene under the panel.");
		Bullet("Background and Text colors are set here too.");
		Bullet("Font: pick Default, a font from assets/fonts (the list refreshes while the page is open), "
			"or a Windows font picked from C:\\Windows\\Fonts.");

		SubHeading("Style and fields");
		Bullet("Counter style: Ultralight MIDI Player or MIDITrail.");
		Bullet("Fields: Tick, Time, BPM, Notes, NPS and Polyphony can each be shown or hidden.");

		SubHeading("Graph overlay");
		Paragraph("The Graph overlay draws the same NPS and polyphony numbers as the counter on a scrolling "
			"panel. Its settings (show graph, separate graphs, history seconds, width, height, alignment, "
			"zoom-out span and colours) are in Settings > MOD > Graph.");
	}

	void DrawModPage()
	{
		Heading("MOD tab");
		Paragraph("The MOD tab is a display-only layer. It changes the numbers the note counter and the Graph "
			"show. The notes that are drawn and played are never changed.");

		SubHeading("Note multiplier");
		Bullet("Enable multiplier turns the effect on. With it off, the counter shows the real values.");
		Bullet("Multiplier is a decimal factor applied to every note after the melody. Huge values such as "
			"a googol (10^100) are supported.");
		Bullet("Target note count solves the multiplier for the loaded song so the counter lands on the "
			"count you type.");
		Bullet("Presets fill in 1 million, 1 trillion or a googol. Randomise presets and Re-roll give a "
			"random count of that size so the counter reads like a real note total.");
		Bullet("Formula: displayed = (notes - melody) x multiplier + melody.");

		SubHeading("Melody, threshold and tracks");
		Bullet("Melody notes leaves the first notes at their real count. NPS and polyphony stay realistic "
			"while these play.");
		Bullet("NPS/Poly boost threshold only boosts NPS and polyphony once they climb above the value.");
		Bullet("Tracks the multiplier applies to: untick a track to add its notes back at 1x. Multiply all "
			"and Multiply none do the whole list at once. Weights are saved only when they differ from 1.");
		Bullet("Multiply graph also inflates the Graph overlay's lines so the graph matches the counter.");

		SubHeading("Counter source");
		Paragraph("Settings > MIDI > Counter source can load a .CJCMCG chart to drive the counter and graph "
			"instead of the MIDI's own notes. If the chart's timeline does not match the song, Comet warns "
			"you and can stretch the chart onto the song's length.");
	}

	void DrawLargeFilesPage()
	{
		Heading("Large MIDI files");
		Paragraph("Comet is built for huge files. Most of this work happens by itself, so a big file just loads.");

		SubHeading("Archives and repeats");
		Bullet("Archives are streamed while they decompress, so a file that expands to more than the "
			"machine's RAM can still be parsed.");
		Bullet("Tracks that repeat byte-for-byte are decoded once and counted, not decoded again for every "
			"repeat. When the repeats do not fit in memory, they are merged once and the counter still "
			"counts every note the file holds.");
		Bullet("Tracks that differ only in their name are folded together, but only when the notes cannot "
			"all be stored, so an ordinary file never merges two real tracks.");

		SubHeading("Loading options");
		Bullet("Settings > MIDI > MIDI loading threads: single-threaded or multi-threaded loading.");
		Bullet("Time-based loading loads MIDI files whose timing is in seconds instead of PPQ ticks.");
		Bullet("Fast DeDupe checks every byte of a repeated archive layer before it is filled in. A layer "
			"that is not a true repeat is read in full, so notes and the note-block index cannot change. "
			"Saved in config.yml.");

		SubHeading("Check the result");
		Paragraph("File > Load report shows parse, decompress, merge and index times, tracks, notes, key "
			"range, repeats counted instead of decoded, and how much of the note store the song needed.");
	}

	void DrawRenderingPage()
	{
		Heading("Rendering video");
		Paragraph("Use File > Render to video. The currently loaded MIDI is rendered with the current renderer "
			"and visual settings.");

		SubHeading("FFmpeg");
		Paragraph("Rendering needs FFmpeg. The dialog shows whether FFmpeg is installed, can detect it, and "
			"has a link to get it if it is missing.");

		SubHeading("Input and output");
		Bullet("Input: include audio, and show the Comet watermark.");
		Bullet("Output format: MP4, MOV or AVI.");
		Bullet("Encoding: GPU encoding when available, codec, preset, constant or variable bitrate, bitrate "
			"or CRF, and advanced FFmpeg options.");
		Bullet("Rendering: resolution, framerate, output path, transparency mask, and a render range for "
			"short previews.");

		SubHeading("Stopping a render");
		Paragraph("Press Esc at any time to cancel. The part of the video rendered so far is saved.");

		SubHeading("Batch renders");
		Paragraph("Comet --render <output folder or video> <midi>... [--headless] [--fps N] [--size WxH] "
			"renders each input file in turn. Give a folder as the output and each song becomes a video "
			"named after the file. --headless hides the window; the process exits when the queue is done.");
	}

	void DrawThemesPage()
	{
		Heading("Themes");
		Paragraph("Themes change the look of Comet's own interface: windows, buttons, menus and text.");

		Bullet("Open Settings > App > Theme to see the theme list with colour previews. Click a theme to apply "
			"it at once.");
		Bullet("Reload theme list rescans the theme folder; Open themes folder opens assets/themes.");
		Bullet("Comet light and Comet dark are built in. A dark theme also uses a dark native window title bar.");
		Bullet("Custom themes are YAML files placed in the themes folder.");
		Bullet("Themes only change Comet's UI. Note colors, the counter look and renderer settings are set on "
			"the Visual tab.");
	}

	void DrawTroubleshootingPage()
	{
		Heading("Troubleshooting");
		Paragraph("If something goes wrong, this is the quickest way to find the cause or report it.");

		SubHeading("A MIDI will not play or count correctly");
		Bullet("Open File > Load report. It shows what the last load found: tracks, notes, keys used, "
			"repeats counted instead of decoded, and how long each step took. Copy puts the same text on "
			"the clipboard; your profile folder name is hidden in it.");
		Bullet("Run File > Diagnose MIDI on the file for the built-in diagnoses.");
		Bullet("Try Settings > MIDI: switch loading threads, turn off Fast DeDupe, or turn off time-based "
			"loading if the timing looks wrong.");

		SubHeading("No sound");
		Bullet("Check Settings > Audio: pick an engine that is supported on your PC and check its settings.");
		Bullet("The prerendered engine needs a soundfont. OmniMIDI needs the OmniMIDI driver installed.");

		SubHeading("Video render problems");
		Bullet("Make sure FFmpeg is installed and detected in the Render dialog.");
		Bullet("If GPU encoding is unavailable, update your graphics driver or use software encoding.");
		Bullet("Press Esc to stop a render early; the video is saved up to that point.");

		SubHeading("Updates and support");
		Bullet("Help > Check for updates looks for the newest release of Comet Systematics MOD on GitHub.");
		Bullet("If a crash happens, Comet can send a crash report only if you turned crash reports on in "
			"config.yml. Nothing is sent without your opt-in.");
		ImGui::Spacing();
		HelpLink("Report a problem on GitHub", "https://github.com/systematicmidis/Comet-systematics-MOD/issues");
		HelpLink("Join our Discord server", "https://discord.gg/3QGMZuNpTf");
	}

	void DrawTopicBody(const std::string& id, MIDIApp* app, const std::string& whatsNewIntro)
	{
		if (id == "about") DrawAboutPage(app);
		else if (id == "welcome") DrawWelcomePage();
		else if (id == "whatsnew") DrawWhatsNewPage(whatsNewIntro);
		else if (id == "settings") DrawSettingsOverviewPage();
		else if (id == "files") DrawFilesPage();
		else if (id == "playback") DrawPlaybackPage();
		else if (id == "renderers") DrawRenderersPage();
		else if (id == "counter") DrawCounterPage();
		else if (id == "mod") DrawModPage();
		else if (id == "largefiles") DrawLargeFilesPage();
		else if (id == "rendering") DrawRenderingPage();
		else if (id == "themes") DrawThemesPage();
		else if (id == "troubleshooting") DrawTroubleshootingPage();
	}

	void DrawSidebar(const std::vector<const HelpTopic*>& visible, const char* searchHint,
		std::string& selectedTopic, char* searchInput, size_t searchInputSize, bool& scrollToSelected)
	{
		ImGui::SetNextItemWidth(-1.0f);
		ImGui::InputTextWithHint("##helpSearch", searchHint, searchInput, searchInputSize);
		ImGui::Spacing();

		if (visible.empty())
		{
			ImGui::TextDisabled("...");
			return;
		}

		const char* currentGroup = nullptr;
		bool groupOpen = false;
		for (const HelpTopic* topic : visible)
		{
			if (currentGroup == nullptr || std::string(currentGroup) != topic->group)
			{
				if (currentGroup != nullptr && groupOpen)
					ImGui::TreePop();

				currentGroup = topic->group;
				groupOpen = ImGui::TreeNodeEx(topic->group,
					ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_SpanAvailWidth);
			}

			if (!groupOpen) continue;

			ImGui::PushID(topic->id);
			const bool selected = selectedTopic == topic->id;
			if (ImGui::Selectable(topic->title, selected))
			{
				selectedTopic = topic->id;
				scrollToSelected = true;
			}
			if (selected && scrollToSelected)
			{
				ImGui::SetScrollHereY(0.3f);
				scrollToSelected = false;
			}
			ImGui::PopID();
		}

		if (currentGroup != nullptr && groupOpen)
			ImGui::TreePop();
	}
}

HelpDialog::HelpDialog(MIDIApp* app)
	: Dialog("help_dialog", app->GetLocalization()), app(app) { }

void HelpDialog::OnOpen()
{
	if (window != nullptr)
	{
		std::string translatedTitle = TRANSLATE(GetTitleTranslationKey());
		window->SetTitle(translatedTitle);
	}
	scrollToSelected = true;
}

void HelpDialog::OpenPage(const std::string& pageId)
{
	if (!pageId.empty() && IsKnownTopic(pageId))
		selectedTopic = pageId;

	scrollToSelected = true;
	Open();
}

void HelpDialog::DrawContent()
{
	if (!IsKnownTopic(selectedTopic))
		selectedTopic = "about";

	const float footerHeight =
		ImGui::GetFrameHeightWithSpacing() + ImGui::GetStyle().ItemSpacing.y;

	const std::vector<const HelpTopic*> visible = FilterTopics(searchInput);

	// When the search hides the current topic, jump to the first topic that still matches.
	if (!visible.empty())
	{
		const bool selectedVisible = std::any_of(visible.begin(), visible.end(),
			[this](const HelpTopic* topic) { return selectedTopic == topic->id; });
		if (!selectedVisible)
		{
			selectedTopic = visible.front()->id;
			scrollToSelected = true;
		}
	}

	ImGui::BeginChild("##helpSidebar", ImVec2(270.0f, -footerHeight), ImGuiChildFlags_Borders);
	DrawSidebar(visible, TRANSLATE("dialog.help.search.hint").c_str(), selectedTopic,
		searchInput, sizeof(searchInput), scrollToSelected);
	ImGui::EndChild();

	ImGui::SameLine();

	ImGui::BeginChild("##helpContent", ImVec2(0.0f, -footerHeight), ImGuiChildFlags_Borders);
	if (visible.empty())
	{
		ImGui::Spacing();
		ImGui::TextWrapped("%s", TRANSLATE("dialog.help.noresults").c_str());
	}
	else
	{
		char intro[512];
		std::snprintf(intro, sizeof(intro), TRANSLATE("dialog.whatsnew.intro").c_str(), COMET_VERSION);
		DrawTopicBody(selectedTopic, app, intro);
	}
	ImGui::EndChild();

	ImGui::Separator();

	if (ImGui::Button(TRANSLATE("dialog.close").c_str(), ImVec2(120.0f, 0.0f)))
		Close();

	const std::string versionText = std::string("Comet Systematics MOD v") + COMET_VERSION;
	const float textWidth = ImGui::CalcTextSize(versionText.c_str()).x;
	const float rightEdge = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - textWidth;
	if (rightEdge > ImGui::GetCursorPosX())
		ImGui::SameLine(rightEdge);
	else
		ImGui::SameLine();
	ImGui::TextDisabled("%s", versionText.c_str());
}
