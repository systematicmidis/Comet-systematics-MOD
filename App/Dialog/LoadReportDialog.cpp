#include "LoadReportDialog.h"
#include "Utils.h"
#include "imgui.h"
#include "App/Localization/Localization.h"
#include <string>

void LoadReportDialog::DrawContent()
{
	const MIDIApp::LoadReport& report = app->GetLastLoadReport();

	if (!report.valid)
	{
		ImGui::TextDisabled("No MIDI has finished loading yet.");
		ImGui::Spacing();
		ImGui::Separator();
		ImGui::Spacing();
		if (ImGui::Button(TRANSLATE("dialog.close").c_str(), ImVec2(120.0f, 0.0f)))
			Close();
		return;
	}

	ImGui::TextDisabled("The numbers below describe the loaded song, measured when it was parsed.");
	ImGui::Spacing();

	auto row = [](const char* label, const std::string& value)
	{
		ImGui::TextDisabled("%s", label);
		ImGui::SameLine(190.0f);
		ImGui::TextWrapped("%s", value.c_str());
	};

	std::string file = report.path;
	if (!report.entry.empty())
		file += "  (" + report.entry + ")";
	row("File", file);

	row("Size on disk", Utils::FormatFilesize(report.fileBytes, 2));
	if (!report.entry.empty())
		ImGui::TextDisabled("The MIDI is read straight out of the archive; it is never written to disk.");

	row("Parse time", std::to_string(report.parseMilliseconds) + " ms");
	row("Tracks", std::to_string(report.tracks) + " (" + std::to_string(report.noteTracks) +
		" with notes)");
	row("Notes", Utils::FormatWithCommas(report.notes));
	row("Keys used", std::to_string(report.keysUsed) + " of 128");
	row("Length", Utils::FormatDuration2(report.lengthSeconds * 1000.0));
	row("Resolution", std::to_string(report.resolution) + " PPQ");
	row("Tempo changes", std::to_string(report.tempos));
	row("Time signatures", std::to_string(report.timeSignatures));
	if (report.timeBased)
		row("Timing", "time based (the ticks are seconds), not PPQ");

	ImGui::Spacing();
	ImGui::Separator();
	ImGui::Spacing();

	std::string summary = "Comet load report\n";
	summary += "File: " + file + "\n";
	summary += "Size: " + Utils::FormatFilesize(report.fileBytes, 2) + "\n";
	summary += "Parse: " + std::to_string(report.parseMilliseconds) + " ms\n";
	summary += "Tracks: " + std::to_string(report.tracks) + " (" +
		std::to_string(report.noteTracks) + " with notes)\n";
	summary += "Notes: " + std::to_string(report.notes) + "\n";
	summary += "Keys: " + std::to_string(report.keysUsed) + " of 128\n";
	summary += "Length: " + Utils::FormatDuration2(report.lengthSeconds * 1000.0) + "\n";
	summary += "Resolution: " + std::to_string(report.resolution) + " PPQ\n";

	if (ImGui::Button("Copy", ImVec2(120.0f, 0.0f)))
		ImGui::SetClipboardText(summary.c_str());
	ImGui::SameLine();
	if (ImGui::Button(TRANSLATE("dialog.close").c_str(), ImVec2(120.0f, 0.0f)))
		Close();
}
