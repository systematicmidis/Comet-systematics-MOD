#include "DiagnosisDialog.h"
#include "../../MIDI/Diagnosis/BasicDiagnosis.h"
#include "../../Utils.h"
#include <thread>
#include <nfd.h>
#include <filesystem>

void DiagnosisDialog::DrawContent()
{
	Localization* localization = app->GetLocalization();

	if (isDiagnosing)
	{
		diagnosisInfoPanel->Draw();
		ImGui::Separator();
		if (diagnoses && diagnoses->IsRunning())
		{
			if (ImGui::Button(localization->Get("dialog.diagnose.stop", "Stop").c_str()))
			{
				SetRunning(false);
				diagnoses->Stop();
				timer->Stop();
				diagnosisInfoPanel->SetStatus(localization->Get("dialog.diagnose.status.stopped", "Diagnosis stopped."));
			}
		}
		else
		{
			if (ImGui::Button(localization->Get("dialog.diagnose.another", "Diagnose another").c_str()))
			{
				isDiagnosing = false;
			}
			ImGui::SameLine();
			if (ImGui::Button(localization->Get("dialog.diagnose.copy", "Copy to clipboard").c_str()) && diagnoses)
			{
				std::string toCopy = diagnoses->CreateSummaryText();
				ImGui::SetClipboardText(toCopy.c_str());
			}
		}
	}
	else
	{
		ImGui::TextUnformatted(localization->Get("dialog.diagnose.alsorun", "Also run:").c_str());
		ImGui::Checkbox(localization->Get("dialog.diagnose.bmdiag", "Black MIDI Diagnosis").c_str(), &t_blackMidiDiagnosis);
		if (ImGui::Button(localization->Get("dialog.diagnose.clickhere", "Drop MIDI file or click here to start").c_str(), ImVec2(350, 500)))
		{
			std::string path;
			Utils::ChooseFile(path);
			if (!path.empty())
				Start(path.c_str());
		}

		if (ImGui::BeginDragDropTarget())
		{
			if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("DIAGNOSE_MIDI"))
			{
				const char* dropped = (const char*)payload->Data;
				Start(dropped);
			}

			ImGui::EndDragDropTarget();
		}
	}

	ImGui::Separator();
	if (ImGui::Button(localization->Get("dialog.close", "Close").c_str()))
	{
		Stop();
		Close();
	}
}

void DiagnosisDialog::Start(const char* path)
{
	if (diagnoses)
	{
		diagnoses->Stop();
	}

	if (worker.joinable()) worker.join();

	auto filePath = std::filesystem::path(path);

	{
		auto diagnosesPtr = this->diagnoses.get();
		if (diagnosesPtr)
		{
			diagnosesPtr->Stop();
		}
	}

	SetRunning(true);
	std::vector<std::unique_ptr<ADiagnosis>> diagnoses{};
	diagnoses.push_back(std::make_unique<BasicDiagnosis>(app, path));
	if (t_blackMidiDiagnosis)
	{
		diagnoses.push_back(std::make_unique<BlackMIDIDiagnosis>(app, path));
	}
	this->diagnoses = std::make_shared<Diagnoses>(std::move(diagnoses));
	this->diagnosisInfoPanel->SetTitle(filePath.filename().string());
	this->diagnosisInfoPanel->SetDiagnoses(this->diagnoses);

	timer->Start();
	auto diag = this->diagnoses;
	worker = std::thread([diag]() {
		diag->RunAll();
	});
}
