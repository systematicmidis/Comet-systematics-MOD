#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <vector>

#include "MIDI/MIDISequence.h"

// How one track's full original note count is spread over the notes kept after dedupe.
// `/storedNotes` is split into a quotient and a remainder so the counter can add the full track
// total exactly, without losing deduplicated notes to rounding.
struct TrackNoteShare
{
	uint64_t storedNotes = 0;
	uint64_t weightedQuotient = 0;
	uint64_t weightedRemainder = 0;
	uint64_t plainQuotient = 0;
	uint64_t plainRemainder = 0;

	bool operator==(const TrackNoteShare&) const = default;
};

// The per-track half of the note counter. The renderers report how many notes they walked, but
// they have no idea what those notes are worth: a note can belong to a track that the multiplier
// leaves at 1x, farms harder, or was deduplicated across repeated plays.
// This walks the same per-key note lists and adds each note's share instead of 1.
//
// A plain track is counted at 1x; a multiplied track counts its original share times its track
// weight. Each track's original note count is spread over all of its stored notes, so after the
// last note the counter reaches exactly the original MIDI note count.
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
	void Update(const MIDISequence* sequence, uint64_t sequenceID, double playbackSeconds,
		double threshold, const std::vector<TrackNoteShare>& shares, bool wantPolyphony)
	{
		const bool sharesChanged = shares != cachedShares;
		const bool reselecting = sequence != cachedSequence || sequenceID != cachedSequenceID
			|| sharesChanged || threshold < lastThreshold || cursors.size() != KeyCount(sequence)
			|| trackStates.size() != shares.size();
		cachedSequence = sequence;
		cachedSequenceID = sequenceID;
		if (sharesChanged) cachedShares = shares;

		if (reselecting)
		{
			// Different MIDI or weights, or the playhead moved backwards, so rewind and let the
			// loops below walk forward to the current position again.
			cursors.assign(KeyCount(sequence), 0);
			soundingBlocks.assign(KeyCount(sequence), 0);
			trackStates.assign(shares.size(), TrackState{});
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
				if (track < shares.size())
				{
					const TrackNoteShare& share = shares[track];
					TrackState& state = trackStates[track];
					if (state.seen < share.storedNotes)
					{
						AddScheduled(share.weightedQuotient, share.weightedRemainder,
							share.storedNotes, state.weightedAccumulator, playedWeighted);
						AddScheduled(share.plainQuotient, share.plainRemainder,
							share.storedNotes, state.plainAccumulator, playedPlain);
						++state.seen;
					}
					else
					{
						// Safety for a sequence holding more notes than its stored count reported.
						playedWeighted += 1;
					}
				}
				else
				{
					// No track description: count the note once.
					playedWeighted += 1;
				}

				++cursor;
			}
		}

		soundingWeighted = 0;
		soundingPlain = 0;
		if (wantPolyphony)
			CountSounding(*sequence, threshold, shares);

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

	struct TrackState
	{
		uint64_t seen = 0;
		uint64_t weightedAccumulator = 0;
		uint64_t plainAccumulator = 0;
	};

	static std::size_t KeyCount(const MIDISequence* sequence)
	{
		return sequence != nullptr ? sequence->mergedNotes.size() : 0;
	}

	// Adds one stored note's share of a track. The quotient is fixed; the remainder adds one
	// extra note now and then so every stored note is used and the sum equals the track total.
	static void AddScheduled(uint64_t quotient, uint64_t remainder, uint64_t storedNotes,
		uint64_t& accumulator, uint64_t& total)
	{
		if (storedNotes == 0) return;

		uint64_t weight = quotient;
		if (remainder != 0)
		{
			accumulator += remainder;
			if (accumulator >= storedNotes)
			{
				accumulator -= storedNotes;
				++weight;
			}
		}
		total += weight;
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
		const std::vector<TrackNoteShare>& shares)
	{
		long double weighted = 0.0L;
		long double plain = 0.0L;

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
				if (track < shares.size() && shares[track].storedNotes > 0)
				{
					const TrackNoteShare& share = shares[track];
					const long double stored = (long double)share.storedNotes;
					weighted += (long double)share.weightedQuotient
						+ (long double)share.weightedRemainder / stored;
					plain += (long double)share.plainQuotient
						+ (long double)share.plainRemainder / stored;
				}
				else
				{
					weighted += 1.0L;
				}
			}
		}

		soundingWeighted = (uint64_t)std::llround(weighted);
		soundingPlain = (uint64_t)std::llround(plain);
	}

	const MIDISequence* cachedSequence = nullptr;
	uint64_t cachedSequenceID = 0;
	std::vector<TrackNoteShare> cachedShares{};
	std::vector<TrackState> trackStates{};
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
