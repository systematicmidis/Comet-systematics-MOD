#pragma once

#include "App/UI/Dialog.h"
#include "UpdateChecker.h"

// Help > Check for Updates: pick which branch to check, then show what came back.
class UpdateDialog : public Dialog
{
public:
	UpdateDialog(UpdateChecker* checker, Localization* localization)
		: Dialog("update_dialog", localization), checker(checker) {}

	const char* GetTitleTranslationKey() override { return "menu.help.update"; }
	void DrawContent() override;
	void OnOpen() override;
	ImVec2 GetInitialSize() override { return ImVec2(560.0f, 360.0f); }

private:
	void Check();

	UpdateChecker* checker = nullptr;
	UpdateChecker::Source selectedSource = UpdateChecker::Source::Official;
	UpdateChecker::UpdateCheckResult result{};
	bool hasResult = false;
};
