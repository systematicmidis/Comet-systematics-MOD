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
		ImGui::SeparatorText(TRANSLATE("dialog.settings.mod.counter").c_str());
		ImGui::Spacing();
		DrawMultiplierPanel();

		ImGui::Spacing();
		ImGui::Spacing();
		ImGui::SeparatorText(TRANSLATE("dialog.settings.mod.graph").c_str());
		ImGui::Spacing();
		DrawGraphPanel();

		ImGui::Spacing();
		ImGui::Spacing();
		ImGui::SeparatorText(TRANSLATE("dialog.settings.mod.source").c_str());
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

	ImGui::TextWrapped("%s", TRANSLATE("dialog.settings.mod.counter.description").c_str());
	ImGui::Spacing();
	ImGui::TextDisabled("%s", TRANSLATE("dialog.settings.mod.counter.formula").c_str());
	ImGui::Spacing();

	{
		ForumLayout layout("##multiplierLayout", 220.0f);

		layout.AddFieldWithTooltip("##enabled",
			TRANSLATE("dialog.settings.mod.counter.enabled").c_str(),
			TRANSLATE("dialog.settings.mod.counter.enabled.tooltip").c_str(),
			[&]() { ImGui::Checkbox("##multiplierEnabled", &config->multiplier.enabled); });

		layout.AddFieldWithTooltip("##value",
			TRANSLATE("dialog.settings.mod.counter.multiplier").c_str(),
			TRANSLATE("dialog.settings.mod.counter.multiplier.tooltip").c_str(),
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

		layout.AddFieldWithTooltip("##target",
			TRANSLATE("dialog.settings.mod.counter.target").c_str(),
			TRANSLATE("dialog.settings.mod.counter.target.tooltip").c_str(),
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
				if (ImGui::InputTextWithHint("##targetCount",
					TRANSLATE("dialog.settings.mod.counter.target.placeholder").c_str(),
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

					ImGui::TextDisabled("%s %s  ->  %s %s",
						TRANSLATE("dialog.settings.mod.counter.multiplier").c_str(),
						PrettyDigits(config->multiplier.value).c_str(),
						TRANSLATE("dialog.settings.mod.counter.reaches").c_str(),
						PrettyDigits(reaches).c_str());
				}
				else if (totalNotes > 0)
				{
					ImGui::TextDisabled("%s",
						TRANSLATE("dialog.settings.mod.counter.nothing").c_str());
				}
			});

		layout.AddFieldWithTooltip("##melody",
			TRANSLATE("dialog.settings.mod.counter.melody").c_str(),
			TRANSLATE("dialog.settings.mod.counter.melody.tooltip").c_str(),
			[&]() {
				int melodyValue = (int)config->multiplier.melodyNotes;
				ImGui::SetNextItemWidth(-1.0f);
				if (ImGui::InputInt("##melodyNotes", &melodyValue))
					config->multiplier.melodyNotes = (uint64_t)std::max(0, melodyValue);
			});

		layout.AddFieldWithTooltip("##threshold",
			TRANSLATE("dialog.settings.mod.counter.threshold").c_str(),
			TRANSLATE("dialog.settings.mod.counter.threshold.tooltip").c_str(),
			[&]() {
				int threshold = (int)config->multiplier.npsPolyBoostThreshold;
				ImGui::SetNextItemWidth(-1.0f);
				if (ImGui::InputInt("##npsPolyBoostThreshold", &threshold))
					config->multiplier.npsPolyBoostThreshold = (uint64_t)std::max(0, threshold);
			});

		layout.AddFieldWithTooltip("##multiplyGraph",
			TRANSLATE("dialog.settings.mod.counter.multiplygraph").c_str(),
			TRANSLATE("dialog.settings.mod.counter.multiplygraph.tooltip").c_str(),
			[&]() { ImGui::Checkbox("##multiplyGraphEnabled", &config->multiplier.multiplyGraph); });

		layout.AddFieldWithTooltip("##randomizePresets",
			TRANSLATE("dialog.settings.mod.presets.randomize").c_str(),
			TRANSLATE("dialog.settings.mod.presets.randomize.tooltip").c_str(),
			[&]() { ImGui::Checkbox("##randomizePresetValues", &config->multiplier.randomizePresets); });
	}

	ImGui::Spacing();
	ImGui::SeparatorText(TRANSLATE("dialog.settings.mod.presets").c_str());

	{
		struct Preset { const char* labelKey; std::string digits; bool randomizable; };
		static const Preset presets[] = {
			{ nullptr, std::string("65522"), true }, // a plain number needs no translation
			{ "dialog.settings.mod.presets.million", Pow10Digits(6), true },
			{ "dialog.settings.mod.presets.trillion", Pow10Digits(12), true },
			{ "dialog.settings.mod.presets.googol", Pow10Digits(100), true },
			// Randomising the off switch would defeat the point of it.
			{ "dialog.settings.mod.presets.disabled", std::string("1"), false },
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

			std::string label = preset.labelKey ? TRANSLATE(preset.labelKey) : "65,522";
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

		if (ImGui::SmallButton(TRANSLATE("dialog.settings.mod.presets.reroll").c_str()))
		{
			// Re-rolling keeps the current size, so the matching preset doesn't have to be
			// hunted for.
			config->multiplier.value = Utils::RandomDecimalDigits(config->multiplier.value.size());
			config->multiplier.enabled = true;
			multiplierInputActive = false;
		}

		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("%s", TRANSLATE("dialog.settings.mod.presets.reroll.tooltip").c_str());
	}

	ImGui::Spacing();
	ImGui::SeparatorText(TRANSLATE("dialog.settings.mod.tracks").c_str());

	if (seq == nullptr || trackTotals.empty())
	{
		ImGui::TextDisabled("%s", TRANSLATE("dialog.settings.mod.tracks.loadhint").c_str());
	}
	else
	{
		ImGui::TextWrapped("%s", TRANSLATE("dialog.settings.mod.tracks.tooltip").c_str());
		ImGui::Spacing();

		const std::size_t multipliedTracks = trackTotals.size() -
			std::min(trackTotals.size(), config->multiplier.unmultipliedTracks.size());
		ImGui::Text("%s: %zu/%zu",
			TRANSLATE("dialog.settings.mod.tracks.multiplied").c_str(),
			multipliedTracks, trackTotals.size());

		if (ImGui::SmallButton(TRANSLATE("dialog.settings.mod.tracks.all").c_str()))
			config->multiplier.unmultipliedTracks.clear();

		ImGui::SameLine();

		if (ImGui::SmallButton(TRANSLATE("dialog.settings.mod.tracks.none").c_str()))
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
					name = TRANSLATE("dialog.settings.mod.track") + " "
						+ std::to_string(track + 1);

				ImGui::PushID((int)track);
				if (ImGui::Checkbox("##multiplyTrack", &multiplied))
					config->multiplier.SetTrackMultiplied(trackIndex, multiplied);

				ImGui::SameLine();
				ImGui::Text("%s", name.c_str());
				ImGui::SameLine();
				ImGui::TextDisabled("(%s %s)",
					Utils::FormatWithCommas(trackTotals[track]).c_str(),
					TRANSLATE("dialog.settings.mod.tracks.notes").c_str());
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

		ImGui::Text("%s: %s %s",
			TRANSLATE("dialog.settings.mod.counter.loaded").c_str(),
			Utils::FormatWithCommas(totalNotes).c_str(),
			TRANSLATE("dialog.settings.mod.counter.notes").c_str());
		ImGui::Text("%s: %s",
			TRANSLATE("dialog.settings.mod.counter.willshow").c_str(),
			Utils::FormatWithCommas(digits).c_str());
		ImGui::TextDisabled("(%s)", Utils::AbbreviateBigNumber(digits).c_str());

		if (excludedNotes > 0)
			ImGui::TextDisabled("%s %s",
				Utils::FormatWithCommas(excludedNotes).c_str(),
				TRANSLATE("dialog.settings.mod.counter.left").c_str());
	}
	else
	{
		ImGui::TextDisabled("%s",
			TRANSLATE("dialog.settings.mod.counter.loadhint").c_str());
	}
}

void SettingsDialog::DrawGraphPanel()
{
	MIDIPlayerConfig* config = app->GetConfig();
	MIDIPlayerConfig::ConfigGraph& graph = config->graph;

	ImGui::TextWrapped("%s", TRANSLATE("dialog.settings.mod.graph.description").c_str());
	ImGui::Spacing();

	ForumLayout layout("##graphLayout", 220.0f);

	layout.AddFieldWithTooltip("##graphEnabled",
		TRANSLATE("dialog.settings.mod.graph.enabled").c_str(),
		TRANSLATE("dialog.settings.mod.graph.enabled.tooltip").c_str(),
		[&]() { ImGui::Checkbox("##showGraph", &graph.enabled); });

	layout.AddFieldWithTooltip("##separate",
		TRANSLATE("dialog.settings.mod.graph.separate").c_str(),
		TRANSLATE("dialog.settings.mod.graph.separate.tooltip").c_str(),
		[&]() { ImGui::Checkbox("##separateGraphs", &graph.separate); });

	layout.AddFieldWithTooltip("##windowSeconds",
		TRANSLATE("dialog.settings.mod.graph.history").c_str(),
		TRANSLATE("dialog.settings.mod.graph.history.tooltip").c_str(),
		[&]() {
			ImGui::SetNextItemWidth(-1.0f);
			ImGui::SliderFloat("##graphWindowSeconds", &graph.windowSeconds, 2.0f, 60.0f, "%.1f s");
		});

	layout.AddFieldWithTooltip("##width",
		TRANSLATE("dialog.settings.mod.graph.width").c_str(),
		TRANSLATE("dialog.settings.mod.graph.width.tooltip").c_str(),
		[&]() {
			ImGui::SetNextItemWidth(-1.0f);
			ImGui::SliderFloat("##graphWidthFraction", &graph.widthFraction, 0.1f, 0.9f, "%.0f%%");
		});

	layout.AddFieldWithTooltip("##height",
		TRANSLATE("dialog.settings.mod.graph.height").c_str(),
		TRANSLATE("dialog.settings.mod.graph.height.tooltip").c_str(),
		[&]() {
			ImGui::SetNextItemWidth(-1.0f);
			ImGui::SliderFloat("##graphHeightFraction", &graph.heightFraction, 0.1f, 0.9f, "%.0f%%");
		});

	layout.AddFieldWithTooltip("##alignment",
		TRANSLATE("dialog.settings.mod.graph.alignment").c_str(),
		TRANSLATE("dialog.settings.mod.graph.alignment.tooltip").c_str(),
		[&]() {
			const std::string names[] = {
				TRANSLATE("dialog.settings.mod.graph.alignment.0"),
				TRANSLATE("dialog.settings.mod.graph.alignment.1"),
				TRANSLATE("dialog.settings.mod.graph.alignment.2"),
			};
			ImGui::SetNextItemWidth(-1.0f);
			if (ImGui::BeginCombo("##graphAlignment", names[(int)graph.alignment].c_str()))
			{
				for (int i = 0; i < 3; i++)
				{
					if (ImGui::Selectable(names[i].c_str(), (int)graph.alignment == i))
						graph.alignment = (NoteCounterAlignment)i;
				}
				ImGui::EndCombo();
			}
		});

	layout.AddFieldWithTooltip("##zoomOut",
		TRANSLATE("dialog.settings.mod.graph.zoomout").c_str(),
		TRANSLATE("dialog.settings.mod.graph.zoomout.tooltip").c_str(),
		[&]() {
			ImGui::SetNextItemWidth(-1.0f);
			ImGui::SliderFloat("##zoomOutMin", &graph.zoomOutMinSeconds, 0.1f, 5.0f, "%.1f s");
			ImGui::SetNextItemWidth(-1.0f);
			ImGui::SliderFloat("##zoomOutMax", &graph.zoomOutMaxSeconds, 0.1f, 10.0f, "%.1f s");
		});

	DrawColorField(layout, "##npsColor",
		TRANSLATE("dialog.settings.mod.graph.npscolor").c_str(),
		TRANSLATE("dialog.settings.mod.graph.npscolor.tooltip").c_str(), graph.npsColor);
	DrawColorField(layout, "##polyColor",
		TRANSLATE("dialog.settings.mod.graph.polycolor").c_str(),
		TRANSLATE("dialog.settings.mod.graph.polycolor.tooltip").c_str(), graph.polyColor);
}

void SettingsDialog::DrawCounterSourcePanel()
{
	MIDIPlayerConfig* config = app->GetConfig();
	const CJCMCGChart* chart = app->GetCounterChart();

	ImGui::TextWrapped("%s", TRANSLATE("dialog.settings.mod.source.description").c_str());
	ImGui::Spacing();

	std::string path = app->GetCounterSourcePath();
	if (path.empty())
		path = config->midi.cjcmcgPath;

	if (path.empty())
		ImGui::TextDisabled("%s", TRANSLATE("dialog.settings.mod.source.none").c_str());
	else
		ImGui::TextWrapped("%s", path.c_str());

	ImGui::Spacing();

	if (ImGui::Button(TRANSLATE("dialog.settings.mod.source.browse").c_str()))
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
	if (ImGui::Button(TRANSLATE("dialog.settings.mod.source.clear").c_str()))
	{
		app->ClearCounterSource();
		config->midi.cjcmcgPath.clear();
	}
	ImGui::EndDisabled();

	ImGui::SameLine();
	ImGui::BeginDisabled(config->midi.cjcmcgPath.empty() || chart != nullptr);
	if (ImGui::Button(TRANSLATE("dialog.settings.mod.source.load").c_str()))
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
		ImGui::Text("%s: %s",
			TRANSLATE("dialog.settings.mod.source.notes").c_str(),
			Utils::FormatWithCommas(chart->totalNotes).c_str());
		ImGui::Text("%s: %s",
			TRANSLATE("dialog.settings.mod.source.ticks").c_str(),
			Utils::FormatWithCommas((unsigned long long)chart->tickCount).c_str());
		ImGui::Text("%s: %s",
			TRANSLATE("dialog.settings.mod.source.length").c_str(),
			Utils::FormatDuration2(chart->LengthSeconds() * 1000.0).c_str());
	}
}
