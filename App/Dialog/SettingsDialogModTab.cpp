#include "SettingsDialog.h"
#include "Utils.h"

#include "App/MIDIApp.h"
#include "MIDI/MIDISequence.h"
#include "MIDI/CJCMCGChart.h"
#include "Render/NoteCounter/NoteMultiplier.h"

#include "App/UI/Layout/ForumLayout.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

using namespace Comet::UI::Layout;

namespace
{
	std::string Pow10Digits(int zeros)
	{
		return "1" + std::string((std::size_t)std::max(0, zeros), '0');
	}

	std::string ShortCount(const std::string& digits)
	{
		return digits.size() > 7 ? Utils::AbbreviateBigNumber(digits) : digits;
	}

	void DrawColorField(ForumLayout& layout, const char* id, const char* label,
		const char* tooltip, ImVec4& color)
	{
		layout.AddFieldWithTooltip(id, label, tooltip, [&color]() {
			float rgba[4] = { color.x, color.y, color.z, color.w };
			ImGui::SetNextItemWidth(-1.0f);
			if (ImGui::ColorEdit4("##color", rgba,
				ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_AlphaBar))
				color = ImVec4(rgba[0], rgba[1], rgba[2], rgba[3]);
		});
	}
}

std::string SettingsDialog::ParseCount(const char* text)
{
	std::string digits;
	for (const char* c = text; c != nullptr && *c != '\0'; ++c)
	{
		if (*c >= '0' && *c <= '9')
			digits.push_back(*c);
	}

	const std::size_t first = digits.find_first_not_of('0');
	if (first == std::string::npos)
		return "";

	return digits.substr(first);
}

std::string SettingsDialog::PrettyDigits(const std::string& digits)
{
	return ShortCount(digits);
}

const std::vector<uint64_t>& SettingsDialog::TrackNoteTotals(const MIDISequence* sequence)
{
	if (sequence == trackTotalsSequence)
		return trackNoteTotals;

	trackTotalsSequence = sequence;
	trackNoteTotals.clear();

	if (sequence == nullptr)
		return trackNoteTotals;

	const std::size_t trackCount = std::max<std::size_t>(1, sequence->noteTrackCount);
	trackNoteTotals.assign(trackCount, 0);

	// Every note carries its track index, so one pass over the per-key lists is enough.
	for (const NoteSequence& notes : sequence->mergedNotes)
	{
		const std::size_t count = notes.Size();
		for (std::size_t i = 0; i < count; ++i)
		{
			const uint16_t track = notes.GetTrack(i);
			if (track < trackNoteTotals.size())
				trackNoteTotals[track]++;
		}
	}

	return trackNoteTotals;
}

void SettingsDialog::DrawModTab()
{
	if (ImGui::IsWindowAppearing())
	{
		multiplierInputActive = false;
		multiplierTargetActive = false;
	}

	if (ImGui::BeginChild("##modTabScroll", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None))
	{
		DrawMultiplierPanel();

		ImGui::Spacing();
		ImGui::Spacing();
		ImGui::SeparatorText("Graph overlay");
		ImGui::Spacing();
		DrawGraphPanel();

		ImGui::Spacing();
		ImGui::Spacing();
		ImGui::SeparatorText("Counter source");
		ImGui::Spacing();
		DrawCounterSourcePanel();
	}
	ImGui::EndChild();
}

void SettingsDialog::DrawMultiplierPanel()
{
	MIDIPlayerConfig* config = app->GetConfig();
	MIDISequence* seq = app->GetRendererSequence();

	const uint64_t totalNotes = seq != nullptr ? (uint64_t)std::max<long long>(0, seq->notes) : 0;

	const std::vector<uint64_t>& trackTotals = TrackNoteTotals(seq);

	// Notes kept out of the multiplication by the per-track selection.
	uint64_t excludedNotes = 0;
	for (uint16_t track : config->multiplier.unmultipliedTracks)
	{
		if (track < trackTotals.size())
			excludedNotes += trackTotals[track];
	}

	const uint64_t melody = std::min(config->multiplier.melodyNotes, totalNotes);
	const uint64_t applied = totalNotes > excludedNotes ? totalNotes - excludedNotes : 0;
	const uint64_t melodyClamped = std::min(melody, applied);
	const uint64_t farmingNotes = applied > melodyClamped ? applied - melodyClamped : 0;

	ImGui::TextWrapped(
		"The note multiplier inflates the numbers shown by the note counter overlay. "
		"Actual notes, rendering and audio are left untouched - this is purely cosmetic.");
	ImGui::Spacing();
	ImGui::TextDisabled("displayed = (notes - melody) x multiplier + melody");
	ImGui::Spacing();

	{
		ForumLayout layout("##multiplierLayout", 220.0f);

		layout.AddFieldWithTooltip("##enabled", "Enable multiplier",
			"When disabled, the counter shows the real note, NPS and polyphony values.",
			[&]() { ImGui::Checkbox("##multiplierEnabled", &config->multiplier.enabled); });

		layout.AddFieldWithTooltip("##value", "Multiplier",
			"Decimal factor applied to every note past the melody. Very large values "
			"(a googol and beyond) are supported.",
			[&]() {
				if (!multiplierInputActive)
					std::snprintf(multiplierInput, sizeof(multiplierInput), "%s",
						config->multiplier.value.c_str());

				ImGui::SetNextItemWidth(-1.0f);
				if (ImGui::InputText("##customMultiplier", multiplierInput,
					sizeof(multiplierInput),
					ImGuiInputTextFlags_CharsDecimal | ImGuiInputTextFlags_AutoSelectAll))
				{
					const std::string typed = Utils::NormalizeDecimalDigits(multiplierInput);
					if (typed.size() <= MAX_COUNTER_DIGITS)
						config->multiplier.value = typed;
				}

				multiplierInputActive = ImGui::IsItemActive();
			});

		layout.AddFieldWithTooltip("##target", "Target note count",
			"Type the count you want the counter to reach. The multiplier above is solved "
			"for the currently loaded MIDI (rounded to the nearest whole factor).",
			[&]() {
				// While the box isn't being edited it mirrors the count the current
				// multiplier projects, so it doubles as a preview of the counter.
				if (!multiplierTargetActive && totalNotes > 0)
				{
					const std::string projected = config->multiplier.IsActive()
						? NoteMultiplier::CountDigits(config, totalNotes, excludedNotes)
						: std::to_string(totalNotes);
					std::snprintf(multiplierTargetInput, sizeof(multiplierTargetInput), "%s",
						projected.c_str());
				}

				ImGui::BeginDisabled(farmingNotes == 0);

				ImGui::SetNextItemWidth(-1.0f);
				if (ImGui::InputTextWithHint("##targetCount", "e.g. 93000000",
					multiplierTargetInput, sizeof(multiplierTargetInput),
					ImGuiInputTextFlags_CharsDecimal | ImGuiInputTextFlags_AutoSelectAll))
				{
					const std::string target = ParseCount(multiplierTargetInput);

					if (target.size() > MAX_COUNTER_DIGITS)
					{
						// The counter can never reach a count this long, so refuse it.
					}
					else if (!target.empty())
					{
						const std::string numerator =
							Utils::BigSubU64(Utils::BigSubU64(target, melody), excludedNotes);
						const std::string factor =
							Utils::BigDivU64(numerator, farmingNotes, nullptr);

						config->multiplier.value = (factor.empty() || factor == "0") ? "1" : factor;
						config->multiplier.enabled = config->multiplier.value != "1";
					}
				}

				multiplierTargetActive = ImGui::IsItemActive();
				ImGui::EndDisabled();

				if (farmingNotes > 0)
				{
					const std::string reaches = config->multiplier.IsActive()
						? NoteMultiplier::CountDigits(config, totalNotes, excludedNotes)
						: std::to_string(totalNotes);

					ImGui::TextDisabled("Multiplier %s  ->  counter reaches %s",
						PrettyDigits(config->multiplier.value).c_str(),
						PrettyDigits(reaches).c_str());
				}
				else if (totalNotes > 0)
				{
					ImGui::TextDisabled(
						"Nothing to multiply: the tracks you kept are all within the melody.");
				}
			});

		layout.AddFieldWithTooltip("##melody", "Melody notes",
			"Leading notes that are NOT multiplied. NPS and polyphony also stay realistic "
			"while these are playing; only the farming notes (total - melody) get multiplied.",
			[&]() {
				int melodyValue = (int)config->multiplier.melodyNotes;
				ImGui::SetNextItemWidth(-1.0f);
				if (ImGui::InputInt("##melodyNotes", &melodyValue))
					config->multiplier.melodyNotes = (uint64_t)std::max(0, melodyValue);
			});

		layout.AddFieldWithTooltip("##threshold", "NPS/Poly boost threshold",
			"After the melody has finished, only boost NPS and polyphony once they climb "
			"above this value. 0 = always boost. Notes from unticked tracks are never "
			"boosted, however high the rates get.",
			[&]() {
				int threshold = (int)config->multiplier.npsPolyBoostThreshold;
				ImGui::SetNextItemWidth(-1.0f);
				if (ImGui::InputInt("##npsPolyBoostThreshold", &threshold))
					config->multiplier.npsPolyBoostThreshold = (uint64_t)std::max(0, threshold);
			});

		layout.AddFieldWithTooltip("##multiplyGraph", "Multiply graph",
			"When on, the Graph overlay's NPS and polyphony lines are inflated by the "
			"multiplier too, so the graph matches the counter.",
			[&]() { ImGui::Checkbox("##multiplyGraphEnabled", &config->multiplier.multiplyGraph); });

		layout.AddFieldWithTooltip("##randomizePresets", "Randomise presets",
			"Clicking a preset then hands back a random number of that size instead of a "
			"round 1 followed by zeros, so the counter reads like a real note count.",
			[&]() { ImGui::Checkbox("##randomizePresetValues", &config->multiplier.randomizePresets); });
	}

	ImGui::Spacing();
	ImGui::SeparatorText("Presets");

	{
		struct Preset { const char* name; std::string digits; bool randomizable; };
		static const Preset presets[] = {
			{ "65,522", std::string("65522"), true },
			{ "1 million", Pow10Digits(6), true },
			{ "1 trillion", Pow10Digits(12), true },
			{ "googol (10^100)", Pow10Digits(100), true },
			// Randomising the off switch would defeat the point of it.
			{ "Disabled (1)", std::string("1"), false },
		};

		for (std::size_t i = 0; i < sizeof(presets) / sizeof(presets[0]); ++i)
		{
			const Preset& preset = presets[i];
			const bool randomize = config->multiplier.randomizePresets && preset.randomizable;

			// A randomised value can't be matched exactly, so while randomising the preset
			// whose size the multiplier has stays highlighted.
			const bool isSelected = randomize
				? config->multiplier.value.size() == preset.digits.size()
				: config->multiplier.value == preset.digits;

			std::string label = preset.name;
			if (totalNotes > 0)
			{
				const std::string shown =
					randomize && isSelected ? config->multiplier.value : preset.digits;
				const std::string projected =
					NoteMultiplier::CountDigitsWith(totalNotes, shown, melody, excludedNotes);

				label += "  ->  ";
				label += ShortCount(projected);
			}

			ImGui::PushID((int)i);
			if (ImGui::Selectable(label.c_str(), isSelected))
			{
				const std::string chosen = randomize
					? Utils::RandomDecimalDigits(preset.digits.size())
					: preset.digits;

				config->multiplier.value = chosen;
				config->multiplier.enabled = chosen != "1";
				multiplierInputActive = false;
			}
			ImGui::PopID();
		}

		if (ImGui::SmallButton("Re-roll"))
		{
			// Re-rolling keeps the current size, so the matching preset doesn't have to be
			// hunted for.
			config->multiplier.value = Utils::RandomDecimalDigits(config->multiplier.value.size());
			config->multiplier.enabled = true;
			multiplierInputActive = false;
		}
	}

	ImGui::Spacing();
	ImGui::SeparatorText("Tracks the multiplier applies to");

	if (seq == nullptr || trackTotals.empty())
	{
		ImGui::TextDisabled("Load a MIDI to choose which tracks get multiplied.");
	}
	else
	{
		ImGui::TextWrapped(
			"Untick a track and its notes are added back at 1x in every row - notes, NPS and "
			"polyphony - so a melody or a solo can stay realistic while the rest runs away.");
		ImGui::Spacing();

		const std::size_t multipliedTracks = trackTotals.size() -
			std::min(trackTotals.size(), config->multiplier.unmultipliedTracks.size());
		ImGui::Text("Multiplied: %zu/%zu tracks", multipliedTracks, trackTotals.size());

		if (ImGui::SmallButton("Multiply all"))
			config->multiplier.unmultipliedTracks.clear();

		ImGui::SameLine();

		if (ImGui::SmallButton("Multiply none"))
		{
			config->multiplier.unmultipliedTracks.clear();
			for (std::size_t track = 0; track < trackTotals.size(); track++)
				config->multiplier.unmultipliedTracks.push_back((uint16_t)track);
		}

		ImGui::Spacing();

		if (ImGui::BeginChild("##multiplierTracks", ImVec2(0.0f, 200.0f), ImGuiChildFlags_Borders))
		{
			for (std::size_t track = 0; track < trackTotals.size(); track++)
			{
				const uint16_t trackIndex = (uint16_t)track;
				bool multiplied = config->multiplier.IsTrackMultiplied(trackIndex);

				std::string name = track < seq->noteTrackNames.size()
					? seq->noteTrackNames[track]
					: std::string();
				if (name.empty())
					name = "Track " + std::to_string(track + 1);

				ImGui::PushID((int)track);
				if (ImGui::Checkbox("##multiplyTrack", &multiplied))
					config->multiplier.SetTrackMultiplied(trackIndex, multiplied);

				ImGui::SameLine();
				ImGui::Text("%s", name.c_str());
				ImGui::SameLine();
				ImGui::TextDisabled("(%s notes)",
					Utils::FormatWithCommas(trackTotals[track]).c_str());
				ImGui::PopID();
			}
		}
		ImGui::EndChild();
	}

	ImGui::Spacing();
	ImGui::Separator();

	if (totalNotes > 0)
	{
		const std::string digits = config->multiplier.IsActive()
			? NoteMultiplier::CountDigits(config, totalNotes, excludedNotes)
			: std::to_string(totalNotes);

		ImGui::Text("Loaded MIDI: %s notes", Utils::FormatWithCommas(totalNotes).c_str());
		ImGui::Text("Counter will show: %s", Utils::FormatWithCommas(digits).c_str());
		ImGui::TextDisabled("(%s)", Utils::AbbreviateBigNumber(digits).c_str());

		if (excludedNotes > 0)
			ImGui::TextDisabled("%s of those notes are left out of the multiplier.",
				Utils::FormatWithCommas(excludedNotes).c_str());
	}
	else
	{
		ImGui::TextDisabled("Load a MIDI to preview the resulting note count.");
	}
}

void SettingsDialog::DrawGraphPanel()
{
	MIDIPlayerConfig* config = app->GetConfig();
	MIDIPlayerConfig::ConfigGraph& graph = config->graph;

	ImGui::TextWrapped(
		"The Graph overlay plots the same NPS and polyphony numbers the note counter shows, "
		"on a scrolling panel anchored to the left by default.");
	ImGui::Spacing();

	ForumLayout layout("##graphLayout", 220.0f);

	layout.AddFieldWithTooltip("##graphEnabled", "Show graph",
		"Draw the NPS/polyphony graph while the counter is visible.",
		[&]() { ImGui::Checkbox("##showGraph", &graph.enabled); });

	layout.AddFieldWithTooltip("##separate", "Separate graphs",
		"Draw NPS and polyphony as two stacked graphs, each with its own y-axis, instead "
		"of overlaying both lines on one shared axis.",
		[&]() { ImGui::Checkbox("##separateGraphs", &graph.separate); });

	layout.AddFieldWithTooltip("##windowSeconds", "History (seconds)",
		"Seconds of history kept on screen at once.",
		[&]() {
			ImGui::SetNextItemWidth(-1.0f);
			ImGui::SliderFloat("##graphWindowSeconds", &graph.windowSeconds, 2.0f, 60.0f, "%.1f s");
		});

	layout.AddFieldWithTooltip("##width", "Width",
		"Panel width as a fraction of the window.",
		[&]() {
			ImGui::SetNextItemWidth(-1.0f);
			ImGui::SliderFloat("##graphWidthFraction", &graph.widthFraction, 0.1f, 0.9f, "%.0f%%");
		});

	layout.AddFieldWithTooltip("##height", "Height",
		"Panel height as a fraction of the window.",
		[&]() {
			ImGui::SetNextItemWidth(-1.0f);
			ImGui::SliderFloat("##graphHeightFraction", &graph.heightFraction, 0.1f, 0.9f, "%.0f%%");
		});

	layout.AddFieldWithTooltip("##alignment", "Alignment",
		"Which edge the graph is anchored to.",
		[&]() {
			const char* names[] = { "Top left", "Top center", "Top right" };
			ImGui::SetNextItemWidth(-1.0f);
			if (ImGui::BeginCombo("##graphAlignment", names[(int)graph.alignment]))
			{
				for (int i = 0; i < 3; i++)
				{
					if (ImGui::Selectable(names[i], (int)graph.alignment == i))
						graph.alignment = (NoteCounterAlignment)i;
				}
				ImGui::EndCombo();
			}
		});

	layout.AddFieldWithTooltip("##zoomOut", "Zoom-out span",
		"How long the y-axis spends zooming back out when a peak scrolls off the left "
		"edge: the low end for a short graph, the high end for a tall one.",
		[&]() {
			ImGui::SetNextItemWidth(-1.0f);
			ImGui::SliderFloat("##zoomOutMin", &graph.zoomOutMinSeconds, 0.1f, 5.0f, "%.1f s");
			ImGui::SetNextItemWidth(-1.0f);
			ImGui::SliderFloat("##zoomOutMax", &graph.zoomOutMaxSeconds, 0.1f, 10.0f, "%.1f s");
		});

	DrawColorField(layout, "##npsColor", "NPS colour", "Colour of the NPS line.",
		graph.npsColor);
	DrawColorField(layout, "##polyColor", "Polyphony colour", "Colour of the polyphony line.",
		graph.polyColor);
}

void SettingsDialog::DrawCounterSourcePanel()
{
	MIDIPlayerConfig* config = app->GetConfig();
	const CJCMCGChart* chart = app->GetCounterChart();

	ImGui::TextWrapped(
		"An optional .CJCMCG chart can drive the note counter and the graph instead of the "
		"MIDI's own notes. The MIDI keeps being drawn and played.");
	ImGui::Spacing();

	std::string path = app->GetCounterSourcePath();
	if (path.empty())
		path = config->midi.cjcmcgPath;

	if (path.empty())
		ImGui::TextDisabled("(none - the counter follows the MIDI)");
	else
		ImGui::TextWrapped("%s", path.c_str());

	ImGui::Spacing();

	if (ImGui::Button("Browse..."))
	{
		std::string chosen;
		if (Utils::ChooseFile(chosen, "cjcmcg"))
		{
			if (app->LoadCounterSource(chosen.c_str()))
				config->midi.cjcmcgPath = chosen;
		}
	}

	ImGui::SameLine();
	ImGui::BeginDisabled(path.empty());
	if (ImGui::Button("Clear"))
	{
		app->ClearCounterSource();
		config->midi.cjcmcgPath.clear();
	}
	ImGui::EndDisabled();

	ImGui::SameLine();
	ImGui::BeginDisabled(config->midi.cjcmcgPath.empty() || chart != nullptr);
	if (ImGui::Button("Load"))
	{
		if (!app->LoadCounterSource(config->midi.cjcmcgPath.c_str()))
			config->midi.cjcmcgPath.clear();
	}
	ImGui::EndDisabled();

	if (chart != nullptr)
	{
		ImGui::Spacing();
		ImGui::Separator();
		ImGui::Spacing();
		ImGui::Text("Notes in the chart: %s",
			Utils::FormatWithCommas(chart->totalNotes).c_str());
		ImGui::Text("Ticks: %s",
			Utils::FormatWithCommas((unsigned long long)chart->tickCount).c_str());
		ImGui::Text("Length: %s",
			Utils::FormatDuration2(chart->LengthSeconds() * 1000.0).c_str());
	}
}
