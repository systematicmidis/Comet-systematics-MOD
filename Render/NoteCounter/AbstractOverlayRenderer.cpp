#include "AbstractOverlayRenderer.h"
#include "imgui.h"
#include "Utils.h"

#include <string>

void OverlayUtils::RightAlignedTableText(const char* text)
{
	float textWidth = ImGui::CalcTextSize(text).x;
	float avail = ImGui::GetContentRegionAvail().x;

	if (avail > textWidth)
	{
		ImGui::SetCursorPosX(ImGui::GetCursorPosX() + avail - textWidth);
		ImGui::TextUnformatted(text);
		return;
	}

	// A huge multiplied count is wider than its column. Wrapping it onto a second line looked
	// broken, so show it abbreviated ("27.11 quintillion") and keep the row on one line.
	std::string digits;
	bool numeric = true;
	for (const char* c = text; *c != '\0'; c++)
	{
		if (*c >= '0' && *c <= '9')
			digits.push_back(*c);
		else if (*c != ',')
		{
			numeric = false;
			break;
		}
	}

	const std::string shown = numeric && digits.size() > 3
		? Utils::AbbreviateBigNumber(digits)
		: std::string(text);

	const float shownWidth = ImGui::CalcTextSize(shown.c_str()).x;
	if (avail > shownWidth)
	{
		ImGui::SetCursorPosX(ImGui::GetCursorPosX() + avail - shownWidth);
		ImGui::TextUnformatted(shown.c_str());
		return;
	}

	// Still too wide (an unusual value); this is the old wrap as a last resort.
	float wrapRight = ImGui::GetCursorPosX() + (avail > 0.0f ? avail : ImGui::GetContentRegionMax().x);
	ImGui::PushTextWrapPos(wrapRight);
	ImGui::TextUnformatted(shown.c_str());
	ImGui::PopTextWrapPos();
}