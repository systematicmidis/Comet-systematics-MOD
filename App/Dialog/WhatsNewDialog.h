#pragma once

#include "App/UI/Dialog.h"

class WhatsNewDialog : public Dialog
{
public:
	explicit WhatsNewDialog(Localization* localization)
		: Dialog("whats_new_dialog", localization) {}

	const char* GetTitleTranslationKey() override { return "dialog.whatsnew.title"; }
	void DrawContent() override;
	ImVec2 GetInitialSize() override { return ImVec2(680.0f, 720.0f); }
};
