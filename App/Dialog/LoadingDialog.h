#pragma once
#include "../UI/Dialog.h"
#include "../Progress.h"
#include "../MIDIApp.h"

class LoadingDialog : public Dialog
{
public:
	LoadingDialog(MIDIApp* app) : Dialog("loading", app->GetLocalization()), app(app)
	{
		prog = app->GetProgress();
	}

	const char* GetTitleTranslationKey() override
	{
		return "dialog.loading.title";
	}

	void OnOpen() override;
	void DrawContent() override;
private:
	Progress* prog;
	MIDIApp* app;
	// Cancel was pressed and the loader is still winding down.
	bool cancelling = false;
};