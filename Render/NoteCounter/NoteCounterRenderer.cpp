#include "NoteCounterRenderer.h"
#include "App/Fonts.h"
#include "App/FontList.h"
#include "imgui.h"
#include <algorithm>
#include <string>
#include "Utils.h"
#include "App/MIDIApp.h"
#include "App/Localization/Localization.h"
#include "NoteMultiplier.h"
#include "MIDI/CJCMCGChart.h"
#include "MIDI/MIDISequence.h"
#include "MIDI/TempoMap.h"

static void BeginNextCounterRow(const char* label)
{
	ImGui::TableNextRow();
	ImGui::TableSetColumnIndex(0);
	ImGui::Text(label);
	ImGui::TableSetColumnIndex(1);
}

bool NoteCounterRenderer::IsShown()
{
	MIDIPlayerConfig* config = app->GetConfig();
	return config->render.showCounter;
}

void NoteCounterRenderer::Render(float heightOffset)
{
	MIDIPlayerConfig* config = app->GetConfig();
	ImVec4 bgColor = config->overlayInfo.backgroundCol;
	ImVec4 txtColor = config->overlayInfo.textCol;

	NoteCounterAlignment counterAlignment = config->overlayInfo.overlayAlignment;
	NoteCounterStyle counterStyle = config->overlayInfo.overlayStyle;

	// Which counted notes, NPS and polyphony belong to tracks the multiplier leaves alone. MIDIApp
	// measures this once per frame so the Graph overlay plots exactly these numbers.
	playedPlainNotes = app->GetPlainPlayedNotes();
	plainNotesPerSecond = app->GetPlainNotesPerSecond();
	plainPolyphonyNotes = app->GetPlainPolyphony();

	// font magic (assets fonts and a picked Windows font are both looked up here)
	ImFont* fontToUse = app->GetFontList()->FindFont(config->overlayInfo.selectedFontPath);

	lastCounterYOffset = heightOffset;
	switch (counterAlignment)
	{
		case NoteCounterAlignment::TopLeft:
		{
			ImGui::SetNextWindowPos(ImVec2(0, heightOffset), ImGuiCond_Always, ImVec2(0.0f, 0.0f));
			break;
		}
		case NoteCounterAlignment::TopCenter:
		{
			ImGui::SetNextWindowPos(ImVec2((float)width * 0.5f, heightOffset), ImGuiCond_Always, ImVec2(0.5f, 0.0f));
			break;
		}
		case NoteCounterAlignment::TopRight:
		{
			ImGui::SetNextWindowPos(ImVec2((float)width, heightOffset), ImGuiCond_Always, ImVec2(1.0f, 0.0f));
			break;
		}
	}

	if (fontToUse) ImGui::PushFont(fontToUse);
	else ImGui::PushFont(Fonts::MonoFont);

	float counterScale = config->overlayInfo.scale;
	float minCounterWidth = this->counterWidth * counterScale;

	ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(5.0f * counterScale, 5.0f * counterScale));
	ImGui::PushStyleColor(ImGuiCol_WindowBg, bgColor);
	ImGui::PushStyleColor(ImGuiCol_Text, txtColor);
	ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
	ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(-10.0f, 2.0f));

	
	switch (counterStyle)
	{
		case NoteCounterStyle::UMP:
		{
			ImGui::SetNextWindowSizeConstraints(ImVec2(minCounterWidth, 0.0f), ImVec2(FLT_MAX, FLT_MAX));
			RenderUMP(counterScale);
			break;
		}
		case NoteCounterStyle::MIDITrail:
			RenderMIDITrail(counterScale);
			break;
		default: break;
	}

	ImGui::PopStyleVar(3);
	ImGui::PopStyleColor(2);
	ImGui::PopFont();
}

void NoteCounterRenderer::RenderUMP(float counterScale)
{
	MIDIPlayerConfig* config = app->GetConfig();
	Localization* localization = app->GetLocalization();

	float minCounterWidth = this->counterWidth * counterScale;

	if (ImGui::Begin("noteCounterUMP", nullptr, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoScrollbar))
	{
		ImGui::SetWindowFontScale(counterScale);

		// unfortunate that i have to completely change how i calculate counter width, else it fucks with the overall counter width
		// hence why it was wider than usual when the scale is 1.0 :/

		// `capacity` is the longest value this row can reach for the loaded song. The panel is
		// measured from those instead of the live numbers, so it keeps one width from the first
		// note to the last instead of stepping wider every time a count gains a digit.
		struct CounterRow { std::string label; char value[512]; char capacity[512]; };
		CounterRow rows[6];
		int rowCount = 0;

		uint64_t maxNotes = noteCounterInfo->notesPassed.value;
		uint64_t maxTicks = noteCounterInfo->tick.value;
		double maxSeconds = noteCounterInfo->timeSeconds.value;

		if (const CJCMCGChart* chart = app->GetCounterChart())
		{
			maxNotes = std::max(maxNotes, chart->totalNotes);
			maxTicks = std::max(maxTicks, (uint64_t)chart->tickCount);
			maxSeconds = std::max(maxSeconds, chart->LengthSeconds());
		}
		else if (MIDISequence* seq = app->GetRendererSequence())
		{
			maxNotes = std::max(maxNotes, seq->notes > 0 ? (uint64_t)seq->notes : 0);
			// GetLength() is in ticks, not milliseconds; treating it as milliseconds made the
			// counter reserve room for hours of empty time on songs with a high tick count.
			const double lengthSeconds = seq->CalcLengthMilliseconds() / 1000.0;
			maxSeconds = std::max(maxSeconds, lengthSeconds);

			if (TempoMap* tempoMap = seq->GetTempoMap())
			{
				// A render runs a few seconds past the end of the song, so leave that much headroom.
				const long endTick = tempoMap->SecsToTicksFromMap(seq->resolution, lengthSeconds + 5.0);
				maxTicks = std::max(maxTicks, endTick > 0 ? (uint64_t)endTick : 0);
			}
		}

		// The multiplied total bounds every count and rate the counter can print.
		const std::string maxCount = NoteMultiplier::FormatCount(config, maxNotes);

		if (noteCounterInfo->tick.shown)
		{
			auto ticks = noteCounterInfo->tick.value;
			OverlayUtils::FormatText(rows[rowCount].value, "%s/%u", Utils::FormatWithCommas(ticks > 0 ? ticks : 0).c_str(), noteCounterInfo->ppq.value);
			OverlayUtils::FormatText(rows[rowCount].capacity, "%s/%u", Utils::FormatWithCommas(maxTicks).c_str(), noteCounterInfo->ppq.value);
			rows[rowCount].label = TRANSLATE("counter.tick");
			rowCount++;
		}
		if (noteCounterInfo->timeSeconds.shown)
		{
			OverlayUtils::FormatText(rows[rowCount].value, "%s", Utils::FormatDuration2(noteCounterInfo->timeSeconds.value * 1000).c_str());
			OverlayUtils::FormatText(rows[rowCount].capacity, "%s", Utils::FormatDuration2(maxSeconds * 1000).c_str());
			rows[rowCount].label = TRANSLATE("counter.time");
			rowCount++;
		}
		if (noteCounterInfo->bpm.shown)
		{
			OverlayUtils::FormatText(rows[rowCount].value, "%.1f", noteCounterInfo->bpm.value);
			OverlayUtils::FormatText(rows[rowCount].capacity, "%.1f", std::max(9999.9, noteCounterInfo->bpm.value));
			rows[rowCount].label = TRANSLATE("counter.bpm");
			rowCount++;
		}
		if (noteCounterInfo->notesPassed.shown)
		{
			OverlayUtils::FormatText(rows[rowCount].value, "%s", NoteMultiplier::FormatCount(config, noteCounterInfo->notesPassed.value, playedPlainNotes).c_str());
			OverlayUtils::FormatText(rows[rowCount].capacity, "%s", maxCount.c_str());
			rows[rowCount].label = TRANSLATE("counter.notes");
			rowCount++;
		}
		if (noteCounterInfo->notesPerSecond.shown)
		{
			OverlayUtils::FormatText(rows[rowCount].value, "%s", NoteMultiplier::FormatBoosted(config, noteCounterInfo->notesPerSecond.value, noteCounterInfo->notesPassed.value, plainNotesPerSecond, playedPlainNotes).c_str());
			OverlayUtils::FormatText(rows[rowCount].capacity, "%s", maxCount.c_str());
			rows[rowCount].label = TRANSLATE("counter.nps");
			rowCount++;
		}
		if (noteCounterInfo->polyphony.shown)
		{
			OverlayUtils::FormatText(rows[rowCount].value, "%s", NoteMultiplier::FormatBoosted(config, noteCounterInfo->polyphony.value, noteCounterInfo->notesPassed.value, plainPolyphonyNotes, playedPlainNotes).c_str());
			OverlayUtils::FormatText(rows[rowCount].capacity, "%s", maxCount.c_str());
			rows[rowCount].label = TRANSLATE("counter.poly");
			rowCount++;
		}

		// A proportional font gives every digit a slightly different advance, so measure each
		// value with every digit replaced by the widest digit. Combined with the per-row capacity
		// strings above, that gives the value column one fixed width for the whole song.
		char widestDigit = '0';
		float widestDigitWidth = 0.0f;
		for (char digit = '0'; digit <= '9'; ++digit)
		{
			const char glyph[] = { digit, '\0' };
			const float glyphWidth = ImGui::CalcTextSize(glyph).x;
			if (glyphWidth > widestDigitWidth)
			{
				widestDigitWidth = glyphWidth;
				widestDigit = digit;
			}
		}

		auto widestDigitTextWidth = [&](const char* text)
		{
			std::string valueTemplate = text;
			for (char& c : valueTemplate)
			{
				if (c >= '0' && c <= '9') c = widestDigit;
			}

			return ImGui::CalcTextSize(valueTemplate.c_str()).x;
		};

		float labelColWidth = 0.0f, valueColWidth = 0.0f;
		for (int i = 0; i < rowCount; i++)
		{
			labelColWidth = std::max(labelColWidth, ImGui::CalcTextSize(rows[i].label.c_str()).x);
			valueColWidth = std::max(valueColWidth, widestDigitTextWidth(rows[i].capacity));
			valueColWidth = std::max(valueColWidth, widestDigitTextWidth(rows[i].value));
		}

		float windowPaddingX = 5.0f * counterScale;
		// The style's CellPadding is pushed negative in Render() to pull the columns together, so it
		// can't size the table: using it left the value column too narrow and a huge multiplied
		// count wrapped onto a second line.
		float cellSpacingX = 8.0f * counterScale;
		float naturalContentWidth = labelColWidth + valueColWidth + cellSpacingX * 4.0f;
		float minContentWidth = std::max(0.0f, minCounterWidth - windowPaddingX * 2.0f);
		float tableWidth = std::max(minContentWidth, naturalContentWidth);

		// An absurd count must not stretch the counter over the whole screen: past half of the
		// screen the value is abbreviated (RightAlignedTableText) instead of widening the panel.
		const float maxContentWidth = std::max(minContentWidth,
			ImGui::GetIO().DisplaySize.x * 0.5f - windowPaddingX * 2.0f);
		tableWidth = std::min(tableWidth, maxContentWidth);

		if (ImGui::BeginTable("counterStats", 2, ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_NoClip, ImVec2(tableWidth, 0.0f)))
		{
			ImGui::TableSetupColumn("Name");
			ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthStretch | ImGuiTableColumnFlags_NoClip);

			for (int i = 0; i < rowCount; i++)
			{
				BeginNextCounterRow(rows[i].label.c_str());
				OverlayUtils::RightAlignedTableText(rows[i].value);
			}

			lastCounterWidth = ImGui::GetWindowWidth();
			lastCounterHeight = ImGui::GetWindowHeight();

			ImGui::EndTable();
		}
		ImGui::SetWindowFontScale(1.0f);
	}
	ImGui::End();
}

void NoteCounterRenderer::RenderMIDITrail(float counterScale)
{
	if (ImGui::Begin("noteCounterMIDITrail", nullptr, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoScrollbar))
	{
		ImGui::SetWindowFontScale(counterScale);

		std::stringstream stats;
		
		bool hasFirstField = false;

		if (noteCounterInfo->tick.shown)
		{
			stats << "TICK:" << Utils::FormatWithCommas(noteCounterInfo->tick.value) << "/" << noteCounterInfo->ppq.value;
			hasFirstField = true;
		}

		if (noteCounterInfo->timeSeconds.shown)
		{
			if (hasFirstField) stats << "  ";
			stats << "TIME:" << Utils::FormatDuration2(noteCounterInfo->timeSeconds.value * 1000);
			hasFirstField = true;
		}

		if (noteCounterInfo->bpm.shown)
		{
			if (hasFirstField) stats << "  ";
			stats << "BPM:" << std::fixed << std::setprecision(1) << noteCounterInfo->bpm.value;
			hasFirstField = true;
		}

		if (noteCounterInfo->notesPassed.shown)
		{
			if (hasFirstField) stats << "  ";
			stats << "NOTES:" << NoteMultiplier::FormatCount(app->GetConfig(), noteCounterInfo->notesPassed.value, playedPlainNotes);
			hasFirstField = true;
		}

		if (noteCounterInfo->notesPerSecond.shown)
		{
			if (hasFirstField) stats << "  ";
			stats << "NPS:" << NoteMultiplier::FormatBoosted(app->GetConfig(), noteCounterInfo->notesPerSecond.value, noteCounterInfo->notesPassed.value, plainNotesPerSecond, playedPlainNotes);
			hasFirstField = true;
		}

		if (noteCounterInfo->polyphony.shown)
		{
			if (hasFirstField) stats << "  ";
			stats << "POLY:" << NoteMultiplier::FormatBoosted(app->GetConfig(), noteCounterInfo->polyphony.value, noteCounterInfo->notesPassed.value, plainPolyphonyNotes, playedPlainNotes);
		}

		ImGui::Text(stats.str().c_str());

		lastCounterWidth = ImGui::GetWindowWidth();
		lastCounterHeight = ImGui::GetWindowHeight();

		ImGui::SetWindowFontScale(1.0f);
	}
	ImGui::End();
}

void NoteCounterRenderer::OnResize(int width, int height)
{
	this->width = width;
	this->height = height;
}

float NoteCounterRenderer::GetCounterHeight() const
{
	return lastCounterHeight;
}

glm::vec2 NoteCounterRenderer::GetOverlayPosition() const
{
	MIDIPlayerConfig* config = app->GetConfig();
	NoteCounterAlignment counterAlignment = config->overlayInfo.overlayAlignment;

	float width = (float)lastCounterWidth / (float)this->width;
	float height = GetCounterHeight() / (float)this->height;

	float yPos = 1.0 - height - lastCounterYOffset / (float)this->height;
	switch (counterAlignment)
	{
		case NoteCounterAlignment::TopLeft:
		{
			return glm::vec2(0.0, yPos);
		}
		case NoteCounterAlignment::TopCenter:
		{
			return glm::vec2(0.5f - width * 0.5f, yPos);
		}
		case NoteCounterAlignment::TopRight:
		{
			return glm::vec2(1.0 - width, yPos);
		}
		default:
			return glm::vec2(0.0f);
	}
}

glm::vec2 NoteCounterRenderer::GetOverlaySize() const
{
	float width = lastCounterWidth / (float)this->width;
	float height = GetCounterHeight() / (float)this->height;
	return glm::vec2(width, height);
}