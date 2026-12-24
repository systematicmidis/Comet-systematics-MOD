#pragma once

#include "App/UI/Dialog.h"

#include <string>

class MIDIApp;

// Help window: a searchable topic tree on the left and the selected page on the right.
// It includes the update log (version history), so Help > What's New opens the same window
// on that page. Every control uses Comet's own ImGui look.
class HelpDialog : public Dialog
{
public:
	explicit HelpDialog(MIDIApp* app);

	const char* GetTitleTranslationKey() override { return "dialog.help.title"; }
	void DrawContent() override;
	ImVec2 GetInitialSize() override { return ImVec2(960.0f, 720.0f); }
	void OnOpen() override;

	// Opens the window at a topic ("about", "whatsnew", ...). An empty or unknown id keeps
	// the current topic; the default page is "about".
	void OpenPage(const std::string& pageId);

private:
	MIDIApp* app = nullptr;
	std::string selectedTopic = "about";
	char searchInput[256] = "";
	bool scrollToSelected = false;
};
