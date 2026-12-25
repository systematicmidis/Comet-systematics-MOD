#pragma once

#include <array>
#include <vector>
#include "MIDITrack.h"
#include "Events/TempoEvent.h"
#include "Events/NoteEvent.h"
#include "Events/TimeSignatureEvent.h"
#include <fstream>
#include <memory>
#include "MIDIDefs.h"
#include <atomic>

#define NOTE_BLOCK_SIZE 1024

class TempoMap;

class MIDISequence
{
public:
	const char* name;
	uint16_t resolution;
	uint16_t trackCount;
	std::vector<MIDITrack> tracks{};
	// Name of each note track (0-based, matching NOTE_TRACK_BIT_IDX in the packed note data).
	// Empty when the file didn't name the track.
	std::vector<std::string> noteTrackNames{};
	std::vector<TempoEvent> tempos{};
	std::vector<TimeSignatureEvent> timeSignatures{};
	std::array<NoteSequence, MIDI_KEYS> mergedNotes{};
	std::array<std::vector<NoteBlock>, MIDI_KEYS> noteBlocks{};
	std::vector<MIDIMessageEvent> mergedEvents{};
	std::unique_ptr<TempoMap> tempoMap;
	size_t noteTrackCount;
	// Notes the file really holds. When repeated tracks are only counted, the per-key lists hold
	// fewer than this; noteTrackMultiplicity lets the counter count each stored note once per
	// repeat, so it still reaches this total.
	long long notes = 0;
	// Notes actually stored in mergedNotes. Equal to `notes` unless repeats were collapsed.
	size_t storedNotes = 0;
	// How many byte-identical copies of each note track the file held, indexed like the track
	// index the note data carries. Empty when every track is unique.
	std::vector<uint32_t> noteTrackMultiplicity{};
	// Total notes the file holds for each note track, including repeated tracks and repeated
	// note-ons collapsed while parsing. Indexed like noteTrackMultiplicity.
	std::vector<uint64_t> noteTrackOriginalNotes{};
	// Stored notes in mergedNotes for each note track. The counter spreads noteTrackOriginalNotes
	// over these stored notes so it still reaches the file's total exactly.
	std::vector<uint64_t> noteTrackStoredNotes{};
	long length = 0;
	uint32_t longestNoteLength = 0;
	bool timeBased = false;
	// True when the song is played as 31-EDO (MIDI note numbers are 31-EDO steps): the audio
	// engines map each message to the three tuned lanes (EDO31Tuning::MapMessage) and give the
	// synth the scale tuning. The stored notes keep their keys, so the renderers show them as
	// written.
	bool edo31Tuned = false;
	MIDISequence();
	MIDISequence(const char* name);
	~MIDISequence();

	TempoMap* GetTempoMap();

	long long GetNotes()
	{
		return this->notes;
	}
	long GetLength()
	{
		return this->length;
	}

	// True when the note lists hold fewer notes than the file has, because its repeated tracks
	// were counted instead of copied.
	bool HasRepeatedTracks() const
	{
		return storedNotes < (size_t)notes;
	}

	void SetLength(long length)
	{
		this->length = length;
	}

	double CalcLengthMilliseconds();

	static void Read(std::ifstream* is, size_t size, uint8_t* buf)
	{
		is->read(reinterpret_cast<char*>(buf), size);
	}
	static long ReadVariableLengthValue(std::ifstream* is)
	{
		uint8_t b;
		long value = 0L;
		do
		{
			is->read(reinterpret_cast<char*>(&b), 1);
			value = (value << 7L) | (b & 0x7F);
		} while ((b & 0x80) != 0);
		return value;
	}
	static uint32_t ToInt(uint8_t* bytes)
	{
		uint32_t res = 0;
		for (int i = 0; i < 4; i++)
		{
			res = (res << 8) | static_cast<uint32_t>(bytes[i]);
		}
		return res;
	}
	static uint64_t ToLong(uint8_t* bytes)
	{
		uint64_t res = 0;
		for (int i = 0; i < 8; i++)
		{
			res = (res << 8) | static_cast<uint64_t>(bytes[i]);
		}
		return res;
	}

	// Call this ONLY when loading a new midi.
	[[nodiscard]] static uint64_t NextSequenceID() noexcept
	{
		static std::atomic<uint64_t> sequenceID = 0;
		return sequenceID.fetch_add(1, std::memory_order_relaxed);
	}

	void SetSequenceID(uint64_t id) noexcept { sequenceID = id; }
	[[nodiscard]] uint64_t GetSequenceID() const noexcept { return sequenceID; }
private:
	uint64_t sequenceID = 0;
};