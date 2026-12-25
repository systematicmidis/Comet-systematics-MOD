#pragma once

#include "AbstractMIDILoader.h"
#include <atomic>
#include <memory>
#include <string>
#include <vector>
#include "MIDISequence.h"
#include "IO/ArchiveLoader.h"
#include "IO/MappedFile.h"

class BufferedByteReader;
class MappedFile;

class MultithreadedMIDILoader : public AbstractMIDILoader
{
public:
	MultithreadedMIDILoader(const char* file);
	MultithreadedMIDILoader(std::shared_ptr<InputStream> is);
	~MultithreadedMIDILoader()
	{
		Stop();
	}

	std::unique_ptr<MIDISequence> Load(bool timeBasedLoading = false) override;
	std::unique_ptr<MIDISequence> LoadFromMemory(const uint8_t* data, size_t dataSize, bool timeBasedLoading = false) override;

	// Plays the file as 31-EDO (MIDI note numbers are 31-EDO steps); see MIDI/EDO31Tuning.h.
	void SetEDO31Tuning(bool on) { edo31Tuning = on; }

	// 0 leaves the worker count to the machine; 1 parses on this thread.
	void SetWorkerLimit(size_t workers) { workerLimit = workers; }

	// Exact entry selected in the archive picker. Empty means the largest MIDI wins.
	void SetArchiveEntry(std::string entry) { preferredArchiveEntry = std::move(entry); }

	// Parse every repeated track chunk once and copy it for its repeats. The song is
	// unchanged; only the decode work is deduplicated.
	void SetLayeredDedupe(bool on) { deduplicateRepeatedTracks = on; }

	void Stop() override
	{
		AbstractMIDILoader::Stop();
		running = false;
	}

private:
	// context structure holding raw track bytes before processing
	struct RawTrackChunk
	{
		const uint8_t* data = nullptr;
		size_t length = 0;
		size_t index = 0;
	};

	// isolated worker task to optimize cache usage and eliminate synchronization locks
	ParsedTrack ParseTrackData(RawTrackChunk& chunk, bool collapseRepeats = false);
	template <typename Cursor>
	ParsedTrack ParseTrackDataImpl(Cursor& cursor, size_t chunkIndex, bool collapseRepeats, size_t reserveCount);
	uint32_t ReadVLQ(const uint8_t*& bytesPtr);

	// Parses the proven-repeat stream (preamble MIDI plus one cycle track) without buffering the
	// whole decompressed cycle, then multiplies the cycle's notes by the proven repeat count.
	std::unique_ptr<MIDISequence> LoadProvenRepeat(std::unique_ptr<ArchiveStream> stream,
		const ArchiveLoader::RepeatedCycleInfo& repeat, bool timeBasedLoading);

	// Parses an uncompressed MIDI held in memory and assembles it.
	std::unique_ptr<MIDISequence> LoadFromBytes(const uint8_t* data, size_t dataSize, bool timeBasedLoading);

	// Parses a compressed file as it decompresses, so an archive that expands past this
	// machine's memory can still be loaded.
	std::unique_ptr<MIDISequence> LoadStreamed(std::unique_ptr<ArchiveStream> stream, bool timeBasedLoading);

	// Turns the parsed tracks into the finished sequence (merge, dedupe, tempo map, blocks).
	std::unique_ptr<MIDISequence> Assemble(std::vector<ParsedTrack>& parsedTrackResults,
		uint16_t declaredTracks, uint16_t resolution, bool timeBasedLoading);

	// Folds tracks with identical notes that differ only in their name (or another meta event)
	// into one counted repeat. Only used when the note set cannot be materialised anyway, so an
	// ordinary file never merges two real tracks. Returns the notes still stored.
	uint64_t MergeNoteIdenticalTracks(std::vector<ParsedTrack>& tracks);

	std::string file;
	std::string preferredArchiveEntry;
	std::shared_ptr<InputStream> is;
	std::shared_ptr<ProgressInputStream> pis;
	std::mutex fileMutex;

	std::atomic<bool> running{ false };
	std::atomic<size_t> tracksProcessed{ 0 };
	size_t workerLimit = 0;
	bool deduplicateRepeatedTracks = true;
	bool edo31Tuning = false;

	// Progress of the decompression phase, read by the loading dialog's bar.
	std::atomic<uint64_t> archiveDone{ 0 };
	std::atomic<uint64_t> archiveTotal{ 0 };

	// Time spent decompressing this load, so the report can separate decoding from parsing.
	long long decodeMs = 0;

	std::unique_ptr<MIDISequence> seq;

	// Keep the mapped view / decompressed bytes alive for as long as the loader is.
	std::unique_ptr<MappedFile> mappedFile;
	std::vector<uint8_t> ownedBytes;
};
