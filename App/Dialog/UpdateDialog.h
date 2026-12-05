#pragma once

#include "App/UI/Dialog.h"
#include "UpdateChecker.h"
#include "UpdateBuilder.h"

#include <memory>

// Help > Check for Updates: pick which branch to check, then install the newest release's
// Comet-Release.exe or Comet-Debug.exe. Nothing is compiled on this PC.
class UpdateDialog : public Dialog
{
public:
	UpdateDialog(UpdateChecker* checker, Localization* localization)
		: Dialog("update_dialog", localization), checker(checker)
	{
		builder = UpdateBuilder::Create();
	}

	const char* GetTitleTranslationKey() override { return "menu.help.update"; }
	void DrawContent() override;
	void OnOpen() override;
	ImVec2 GetInitialSize() override { return ImVec2(600.0f, 700.0f); }

private:
	void Check();
	void DrawBuildSection();

	UpdateChecker* checker = nullptr;
	UpdateChecker::Source selectedSource = UpdateChecker::DEFAULT_SOURCE;
	UpdateChecker::UpdateCheckResult result{};
	bool hasResult = false;
	std::shared_ptr<UpdateBuilder> builder;

	// Which prebuilt build to install; it is chosen in the dialog. Nothing is compiled.
	bool debugBuild = false;
};
