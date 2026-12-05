#pragma once

#include "App/MIDIApp.h"
#include "App/UI/Dialog.h"

// File > Load report: what the last load found, so a surprising note count or a load that took
// far longer than expected can be checked without a debugger.
class LoadReportDialog : public Dialog
{
public:
	explicit LoadReportDialog(MIDIApp* app)
		: Dialog("load_report_dialog", app->GetLocalization()), app(app) {}

	const char* GetTitleTranslationKey() override { return "dialog.load_report.title"; }
	void DrawContent() override;
	ImVec2 GetInitialSize() override { return ImVec2(600.0f, 460.0f); }

private:
	MIDIApp* app = nullptr;
};
