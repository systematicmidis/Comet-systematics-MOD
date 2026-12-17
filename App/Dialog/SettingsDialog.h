#pragma once

#include "App/UI/Dialog.h"

#include <cstdint>
#include <string>
#include <vector>

class MIDIApp;
class MIDISequence;

class SettingsDialog : public Dialog
{
public:
	SettingsDialog(MIDIApp* app);
	const char* GetTitleTranslationKey() override { return "dialog.settings.title"; }
	void DrawContent() override;
	ImVec2 GetInitialSize() override { return ImVec2(880.0f, 700.0f); }
	void OnOpen() override;
	// ImGuiWindowFlags GetWindowFlags() override { return ImGuiWindowFlags_NoSavedSettings; }
private:
	MIDIApp* app;

	void DrawAppTab();
	void DrawVisualTab();
	void DrawAudioTab();
	void DrawMIDITab();

	// MOD tab: the note farming multiplier. The Graph overlay lives on the Counter & Stats
	// page and the .CJCMCG counter source on the MIDI tab.
	void DrawModTab();
	void DrawMultiplierPanel();
	void DrawGraphPanel();
	void DrawCounterSourcePanel();

	// The counter can't show more digits than this, so both the multiplier box and the target
	// solver refuse anything longer.
	static constexpr std::size_t MAX_COUNTER_DIGITS = 400;

	// While a field is being edited it must keep the user's text, not the value the config
	// normalised, or every keystroke would fight the writer.
	char multiplierInput[512] = "";
	char multiplierTargetInput[512] = "";
	bool multiplierInputActive = false;
	bool multiplierTargetActive = false;

	// Per-track note totals for the multiplier's track list. Counting walks all the note data, so
	// they are cached until a different MIDI is loaded.
	const MIDISequence* trackTotalsSequence = nullptr;
	uint64_t trackTotalsSequenceID = 0;
	std::vector<uint64_t> trackNoteTotals;
	const std::vector<uint64_t>& TrackNoteTotals(const MIDISequence* sequence);

	static std::string ParseCount(const char* text);
	static std::string PrettyDigits(const std::string& digits);
};
