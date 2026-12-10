#include "WhatsNewDialog.h"
#include "App/Dialog/VersionHistory.h"
#include "App/Localization/Localization.h"
#include "Comet.h"

#include <cstdio>
#include <string>

void WhatsNewDialog::DrawContent()
{
	char intro[512];
	std::snprintf(intro, sizeof(intro),
		TRANSLATE("dialog.whatsnew.intro").c_str(), COMET_VERSION);

	ImGui::TextWrapped("%s", intro);
	ImGui::Spacing();

	const float footerHeight =
		ImGui::GetFrameHeightWithSpacing() + ImGui::GetStyle().ItemSpacing.y;

	if (ImGui::BeginChild("##whatsNewVersions", ImVec2(0.0f, -footerHeight),
		ImGuiChildFlags_Borders))
	{
		const ImVec4 accent = ImGui::GetStyleColorVec4(ImGuiCol_CheckMark);

		for (const CometVersionEntry& entry : GetCometVersionHistory())
		{
			ImGui::TextColored(accent, "%s", entry.version);
			ImGui::SameLine();
			ImGui::TextDisabled("%s", entry.date);

			for (const char* change : entry.changes)
				ImGui::BulletText("%s", change);

			ImGui::Spacing();
			ImGui::Separator();
			ImGui::Spacing();
		}
	}
	ImGui::EndChild();

	if (ImGui::Button(TRANSLATE("dialog.close").c_str(), ImVec2(120.0f, 0.0f)))
		Close();
}
