#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <vector>

#include "MIDI/MIDISequence.h"

// The per-track half of the note counter. The renderers report how many notes they walked, but
// they have no idea what those notes are worth: a note can belong to a track that the multiplier
// leaves at 1x, farms harder, or holds thousands of identical repeats that were never copied.
// This walks the same per-key note lists and adds each note's weight instead of 1.
//
// `weight == 0` is a plain (1x) track, `1` is a normal one, and anything above is that many times
// harder. The resolved weight already folds in a track's repeat count, so a file whose repeats
// were collapsed still counts every note the file holds.
//
// It keeps a cursor per key, so a note is examined once as the playhead passes it. Backwards jumps
// (a seek) and changes of MIDI or weights cost one pass over the notes already played, and nothing
// else is per-frame work.
class TrackNoteCounter
{
public:
	// `threshold` is in the same units as NoteSequence::tick: ticks normally, or
	// seconds * TIME_BASED_MULTIPLIER for a sequence that was loaded time-based. `playbackSeconds`
	// is the clock the renderers use for their own NPS window. Set `wantPolyphony` while the
	// polyphony row is on screen, since counting sounding notes costs more than the rest.
	void Update(const MIDISequence* sequence, double playbackSeconds, double threshold,
		const std::vector<uint64_t>& weights, const std::vector<uint64_t>& plainWeights,
		bool wantPolyphony)
	{
		const bool reselecting = sequence != cachedSequence || weights != cachedWeights
			|| plainWeights != cachedPlainWeights;
		cachedSequence = sequence;
		cachedWeights = weights;
		cachedPlainWeights = plainWeights;

		if (reselecting || threshold < lastThreshold || cursors.size() != KeyCount(sequence))
		{
			// Different MIDI or weights, or the playhead moved backwards, so rewind and let the
			// loops below walk forward to the current position again.
			cursors.assign(KeyCount(sequence), 0);
			soundingBlocks.assign(KeyCount(sequence), 0);
			playedWeighted = 0;
			playedPlain = 0;
			soundingWeighted = 0;
			soundingPlain = 0;
			lastThreshold = 0.0;
			windowComplete = false;
			haveWindowStart = false;
			history.clear();
		}

		lastThreshold = threshold;

		if (sequence == nullptr)
		{
			ResetRates();
			return;
		}

		const auto& byKey = sequence->mergedNotes;
		if (cursors.size() != byKey.size())
			return;

		for (std::size_t key = 0; key < byKey.size(); ++key)
		{
			const NoteSequence& notes = byKey[key];
			const std::size_t count = notes.Size();
			std::size_t& cursor = cursors[key];

			// Each key's notes are sorted by tick, so this stops as soon as it reaches the future.
			while (cursor < count && (double)notes.tick[cursor] <= threshold)
			{
				const uint16_t track = notes.GetTrack(cursor);
				const uint64_t weight = Weight(track, weights);
				if (weight == 0) playedPlain += PlainWeight(track, plainWeights);
				else playedWeighted += weight;

				++cursor;
			}
		}

		soundingWeighted = 0;
		soundingPlain = 0;
		if (wantPolyphony)
			CountSounding(*sequence, threshold, weights, plainWeights);

		// The same one-second window the renderers use for NPS, kept for both parts.
		if (!history.empty() && playbackSeconds < history.back().time)
			history.clear();

		history.push_back({ playbackSeconds, playedWeighted, playedPlain });
		while (!history.empty() && (playbackSeconds - history.front().time) > 1.0)
			history.pop_front();

		const Sample& oldest = history.empty() ? Sample{ playbackSeconds, playedWeighted, playedPlain }
			: history.front();
		notesPerSecondWeighted = playedWeighted >= oldest.weighted ? playedWeighted - oldest.weighted : 0;
		notesPerSecondPlain = playedPlain >= oldest.plain ? playedPlain - oldest.plain : 0;

		// The window only lines up with the renderers' own NPS baseline once it has actually been
		// sampled for a full second; see NotesPerSecondWeighted(). This is measured from when
		// sampling started rather than from the oldest kept sample, so the pop boundary (which sits
		// exactly at one second) can't flip the answer on a floating-point comparison.
		if (!haveWindowStart)
		{
			windowStart = playbackSeconds;
			haveWindowStart = true;
		}

		windowComplete = (playbackSeconds - windowStart) >= 1.0;
	}

	// Passed notes times their weight, i.e. what the multiplier will be applied to.
	uint64_t PlayedWeighted() const { return playedWeighted; }

	// Passed notes from tracks pinned to 1x.
	uint64_t PlayedPlain() const { return playedPlain; }

	// Those notes started within the last second, matching how the renderers measure NPS.
	//
	// Until the history spans a full second its oldest sample isn't a real "one second ago" point,
	// while the renderers' own NPS baseline is the start of playback. Subtracting it would then
	// under-report the window, and the multiplier would inflate a rate that was entirely plain.
	// During that first second the whole passed count is reported instead: it is measured from the
	// same beginning, so it can only under-state the farmed part, never over-state it.
	uint64_t NotesPerSecondWeighted() const { return windowComplete ? notesPerSecondWeighted : playedWeighted; }
	uint64_t NotesPerSecondPlain() const { return windowComplete ? notesPerSecondPlain : playedPlain; }

	// Sounding notes times their weight, and the plain share of them.
	uint64_t PolyphonyWeighted() const { return soundingWeighted; }
	uint64_t PolyphonyPlain() const { return soundingPlain; }

private:
	struct Sample
	{
		double time;
		uint64_t weighted;
		uint64_t plain;
	};

	static std::size_t KeyCount(const MIDISequence* sequence)
	{
		return sequence != nullptr ? sequence->mergedNotes.size() : 0;
	}

	// A track the sequence didn't describe (or a weight list that is too short) is a normal track.
	static uint64_t Weight(uint16_t track, const std::vector<uint64_t>& weights)
	{
		return track < weights.size() ? weights[track] : 1ull;
	}

	static uint64_t PlainWeight(uint16_t track, const std::vector<uint64_t>& plainWeights)
	{
		return track < plainWeights.size() ? plainWeights[track] : 1ull;
	}

	void ResetRates()
	{
		playedWeighted = 0;
		playedPlain = 0;
		soundingWeighted = 0;
		soundingPlain = 0;
		notesPerSecondWeighted = 0;
		notesPerSecondPlain = 0;
		windowComplete = false;
		haveWindowStart = false;
		history.clear();
	}

	// Sounding notes are the ones that started but haven't finished yet. Blocks whose last note has
	// already ended are skipped in bulk, exactly like the renderers' own polyphony pass, so the
	// per-note work is limited to the blocks that are still open. Both totals come from one pass.
	void CountSounding(const MIDISequence& sequence, double threshold,
		const std::vector<uint64_t>& weights, const std::vector<uint64_t>& plainWeights)
	{
		for (std::size_t key = 0; key < sequence.mergedNotes.size() && key < soundingBlocks.size(); ++key)
		{
			const std::vector<NoteBlock>& blocks = sequence.noteBlocks[key];
			if (blocks.empty())
				continue;

			std::size_t& block = soundingBlocks[key];
			while (block < blocks.size() && (double)blocks[block].maxBound <= threshold)
				++block;

			const NoteSequence& notes = sequence.mergedNotes[key];
			const std::size_t cursor = std::min(cursors[key], notes.Size());

			for (std::size_t i = block * NOTE_BLOCK_SIZE; i < cursor; ++i)
			{
				if ((double)(notes.tick[i] + notes.gate[i]) <= threshold)
					continue;

				const uint16_t track = notes.GetTrack(i);
				const uint64_t weight = Weight(track, weights);
				if (weight == 0) soundingPlain += PlainWeight(track, plainWeights);
				else soundingWeighted += weight;
			}
		}
	}

	const MIDISequence* cachedSequence = nullptr;
	std::vector<uint64_t> cachedWeights{};
	std::vector<uint64_t> cachedPlainWeights{};
	std::vector<std::size_t> cursors{};
	std::vector<std::size_t> soundingBlocks{};
	uint64_t playedWeighted = 0;
	uint64_t playedPlain = 0;
	uint64_t soundingWeighted = 0;
	uint64_t soundingPlain = 0;
	uint64_t notesPerSecondWeighted = 0;
	uint64_t notesPerSecondPlain = 0;
	bool windowComplete = false;
	// Playback time of the first sample after a reset, used to tell a real one-second window from a
	// history that has only just started.
	double windowStart = 0.0;
	bool haveWindowStart = false;
	double lastThreshold = 0.0;
	std::deque<Sample> history{};
};
