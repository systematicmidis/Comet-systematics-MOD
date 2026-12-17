#include "SettingsDialog.h"
#include "Utils.h"

#include "App/MIDIApp.h"
#include "MIDI/MIDISequence.h"
#include "MIDI/CJCMCGChart.h"
#include "Render/NoteCounter/NoteCounterInfo.h"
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

	// The leading digits as a double, for the "how far to the target" readout where a couple of
	// digits of precision are all that is wanted (the counter's own numbers stay exact strings).
	double DigitsToDouble(const std::string& digits)
	{
		double value = 0.0;
		std::size_t taken = 0;

		for (char c : digits)
		{
			if (c < '0' || c > '9') continue;

			value = value * 10.0 + (double)(c - '0');
			if (++taken == 18) break;
		}

		for (std::size_t rest = taken; rest < digits.size(); ++rest)
			value *= 10.0;

		return value;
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
	const uint64_t sequenceID = sequence != nullptr ? sequence->GetSequenceID() : 0;
	if (sequence == trackTotalsSequence && sequenceID == trackTotalsSequenceID)
		return trackNoteTotals;

	trackTotalsSequence = sequence;
	trackTotalsSequenceID = sequenceID;
	trackNoteTotals.clear();

	if (sequence == nullptr)
		return trackNoteTotals;

	const std::size_t trackCount = std::max<std::size_t>(1, sequence->noteTrackCount);
	if (sequence->noteTrackOriginalNotes.size() >= trackCount)
	{
		trackNoteTotals.assign(trackCount, 0);
		for (std::size_t track = 0; track < trackCount; ++track)
			trackNoteTotals[track] = sequence->noteTrackOriginalNotes[track];
		return trackNoteTotals;
	}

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

	// A repeated track is stored once and counted many times, so its share is the number of copies
	// the file held. Without this the list adds up to the stored notes instead of the song.
	for (std::size_t track = 0; track < trackNoteTotals.size(); ++track)
	{
		if (track < sequence->noteTrackMultiplicity.size())
			trackNoteTotals[track] *= sequence->noteTrackMultiplicity[track];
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
	}
	ImGui::EndChild();
}

void SettingsDialog::DrawMultiplierPanel()
{
	MIDIPlayerConfig* config = app->GetConfig();
	MIDISequence* seq = app->GetRendererSequence();

	const uint64_t totalNotes = seq != nullptr ? (uint64_t)std::max<long long>(0, seq->notes) : 0;

	const std::vector<uint64_t>& trackTotals = TrackNoteTotals(seq);

	// The two halves the counter works with: the farmed notes, weighted per track, and the notes of
	// the tracks pinned to 1x, which are added back untouched.
	uint64_t weightedNotes = 0;
	uint64_t plainNotes = 0;
	for (std::size_t track = 0; track < trackTotals.size(); ++track)
	{
		const uint16_t weight = config->multiplier.WeightFor((uint16_t)track);
		if (weight == 0) plainNotes += trackTotals[track];
		else weightedNotes += trackTotals[track] * weight;
	}

	const uint64_t melodyClamped = std::min(config->multiplier.melodyNotes, weightedNotes);
	const uint64_t farmingNotes = weightedNotes - melodyClamped;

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
					const std::string projected =
						NoteMultiplier::CountWeighted(config, weightedNotes, plainNotes);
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
						// Solve (target - melody - plain) / farmed for the global factor, with the
						// per-track weights already folded into `farmingNotes`.
						const std::string numerator = Utils::BigSubU64(
							Utils::BigSubU64(target, melodyClamped), plainNotes);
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
					const std::string reaches =
						NoteMultiplier::CountWeighted(config, weightedNotes, plainNotes);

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
				const std::string projected = NoteMultiplier::CountDigitsWith(
					weightedNotes + plainNotes, shown, melodyClamped, plainNotes);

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

		std::size_t multipliedTracks = 0;
		for (std::size_t track = 0; track < trackTotals.size(); track++)
			if (config->multiplier.WeightFor((uint16_t)track) != 0) multipliedTracks++;

		ImGui::Text("%s: %zu/%zu",
			TRANSLATE("dialog.settings.mod.tracks.multiplied").c_str(),
			multipliedTracks, trackTotals.size());

		if (ImGui::SmallButton(TRANSLATE("dialog.settings.mod.tracks.all").c_str()))
			config->multiplier.trackWeights.clear();

		ImGui::SameLine();

		if (ImGui::SmallButton(TRANSLATE("dialog.settings.mod.tracks.none").c_str()))
		{
			for (std::size_t track = 0; track < trackTotals.size(); track++)
				config->multiplier.SetTrackWeight((uint16_t)track, 0);
		}

		ImGui::Spacing();

		if (ImGui::BeginChild("##multiplierTracks", ImVec2(0.0f, 200.0f), ImGuiChildFlags_Borders))
		{
			// A large file lists thousands of tracks, so only the rows on screen are drawn.
			ImGuiListClipper clipper;
			clipper.Begin((int)trackTotals.size());
			while (clipper.Step())
			{
				for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; row++)
				{
					const std::size_t track = (std::size_t)row;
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
					ImGui::BeginDisabled(!multiplied);
					int weight = (int)config->multiplier.WeightFor(trackIndex);
					ImGui::SetNextItemWidth(70.0f);
					if (ImGui::InputInt("##trackWeight", &weight))
						config->multiplier.SetTrackWeight(trackIndex, (uint16_t)std::clamp(weight, 1,
							(int)MIDIPlayerConfig::ConfigMultiplier::MAX_TRACK_WEIGHT));
					ImGui::EndDisabled();

					ImGui::SameLine();
					ImGui::Text("%s", name.c_str());
					ImGui::SameLine();
					ImGui::TextDisabled("(%s %s)",
						Utils::FormatWithCommas(trackTotals[track]).c_str(),
						TRANSLATE("dialog.settings.mod.tracks.notes").c_str());
					ImGui::PopID();
				}
			}
		}
		ImGui::EndChild();
	}

	ImGui::Spacing();
	ImGui::Separator();

	if (totalNotes > 0)
	{
		const std::string digits = NoteMultiplier::CountWeighted(config, weightedNotes, plainNotes);

		ImGui::Text("%s: %s %s",
			TRANSLATE("dialog.settings.mod.counter.loaded").c_str(),
			Utils::FormatWithCommas(totalNotes).c_str(),
			TRANSLATE("dialog.settings.mod.counter.notes").c_str());
		ImGui::Text("%s: %s",
			TRANSLATE("dialog.settings.mod.counter.willshow").c_str(),
			Utils::FormatWithCommas(digits).c_str());
		ImGui::TextDisabled("(%s)", Utils::AbbreviateBigNumber(digits).c_str());

		if (plainNotes > 0)
			ImGui::TextDisabled("%s %s",
				Utils::FormatWithCommas(plainNotes).c_str(),
				TRANSLATE("dialog.settings.mod.counter.left").c_str());

		// How far the counter has got towards the count the multiplier is heading for.
		const uint64_t played = app->GetNoteCounterInfo()->notesPassed.value;
		const double target = DigitsToDouble(digits);
		if (target > 0.0)
		{
			const double percent = std::clamp(100.0 * (double)played / target, 0.0, 100.0);
			const std::string remaining = Utils::BigSubU64(digits, played);
			ImGui::TextDisabled("%.1f%% of %s  -  %s to go", percent,
				Utils::AbbreviateBigNumber(digits).c_str(),
				Utils::AbbreviateBigNumber(remaining).c_str());
		}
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
			// The config stores a fraction, but showing that through "%.0f%%" turned 32% into "0%".
			float percent = graph.widthFraction * 100.0f;
			ImGui::SetNextItemWidth(-1.0f);
			if (ImGui::SliderFloat("##graphWidthFraction", &percent, 10.0f, 100.0f, "%.0f%%"))
				graph.widthFraction = percent / 100.0f;
		});

	layout.AddFieldWithTooltip("##height",
		TRANSLATE("dialog.settings.mod.graph.height").c_str(),
		TRANSLATE("dialog.settings.mod.graph.height.tooltip").c_str(),
		[&]() {
			float percent = graph.heightFraction * 100.0f;
			ImGui::SetNextItemWidth(-1.0f);
			if (ImGui::SliderFloat("##graphHeightFraction", &percent, 10.0f, 100.0f, "%.0f%%"))
				graph.heightFraction = percent / 100.0f;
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
			ImGui::DragFloatRange2("##zoomOutSpan", &graph.zoomOutMinSeconds, &graph.zoomOutMaxSeconds,
				0.05f, 0.1f, 10.0f, "%.1f s", "%.1f s");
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

	if (!app->GetCounterSourceWarning().empty())
	{
		ImGui::Spacing();
		ImGui::TextWrapped("%s", app->GetCounterSourceWarning().c_str());
	}

	// A chart written for a different cut of the song still lines up once its timeline is mapped
	// onto this one, which is enough for a counter that only needs the note density.
	ImGui::Checkbox("Stretch chart to song length", &config->midi.cjcmcgStretch);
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
