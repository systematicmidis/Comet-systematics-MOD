#pragma once
#include "../UI/Dialog.h"
#include "../Localization/Localization.h"
#include "../../MIDI/Diagnosis/Diagnoses.h"
#include "../../MIDI/Diagnosis/BlackMIDIDiagnosis.h"
#include "DiagnosisPanel.h"
#include "../MIDIApp.h"
#include <fstream>
#include <string>
#include <thread>
#include "../../IntervalThread.h"

class DiagnosisDialog : public Dialog
{
public:
	DiagnosisDialog(MIDIApp* app) : Dialog("diagnosis"), app(app)
	{
		diagnosisInfoPanel = new DiagnosisPanel(app);
		timer = std::make_unique<IntervalThread>(16, [this]() {
			if (!isRunning) timer->Stop();
			diagnosisInfoPanel->Update();
		});
	}

	~DiagnosisDialog()
	{
		Stop();
	}

	const char* GetTitle() override
	{
		// The popup id is this pointer, so it must stay alive for the dialog's lifetime.
		static const std::string title = app->GetLocalization()->Get("dialog.diagnose.title", "Diagnose MIDI");
		return title.c_str();
	}

	void DrawContent() override;
	void Start(const char* path);
private:
	void SetRunning(bool running)
	{
		isRunning = running;
		if (running) isDiagnosing = true;
	}
	void Stop()
	{
		if (!isRunning) return;
		// Cancel first: joining a diagnosis that is still scanning would freeze the close.
		if (diagnoses) diagnoses->Stop();
		if (timer) timer->Stop();
		if (worker.joinable()) worker.join();
	}

	bool t_blackMidiDiagnosis = false;
	bool isRunning = false;
	bool isDiagnosing = false;
	std::shared_ptr<Diagnoses> diagnoses;
	MIDIApp* app;
	DiagnosisPanel* diagnosisInfoPanel = nullptr;
	std::ifstream currDiagnosisFile;

	std::unique_ptr<IntervalThread> timer;
	std::thread worker;
};
