#pragma once
#include "../../MIDI/Diagnosis/Diagnoses.h"
#include "DiagnosisFieldView.h"
#include <cstdint>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

class MIDIApp;

class DiagnosisPanel
{
public:
	DiagnosisPanel(MIDIApp* app) : app(app) {};
	void Draw();
	void Update();
	void SetTitle(std::string title)
	{
		titleLabel = title;
	}
	void SetStatus(std::string status)
	{
		statusLabel = std::move(status);
		// A status set from the dialog (stopped) must not be overwritten by the next tick.
		statusLocked = true;
	}
	void SetDiagnoses(std::shared_ptr<Diagnoses> diagnoses);
private:
	MIDIApp* app;
	std::unordered_map<ADiagnosis*, double> progs;
	std::unordered_map<std::shared_ptr<DiagnosisField>, std::shared_ptr<DiagnosisFieldView>> fields;
	std::vector<std::shared_ptr<DiagnosisFieldView>> topLevelViews;
	std::shared_ptr<Diagnoses> diagnoses;
	int lastRunningIdx = 0;
	int64_t started = -1L;
	bool statusLocked = false;

	std::string titleLabel;
	std::string statusLabel;
};
