#include "MultithreadedMIDILoader.h"
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <exception>
#include <execution>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <thread>
#include <unordered_map>
#include "IO/ArchiveLoader.h"
#include "Sequence/SequenceFuncs.h"
#include "TempoMap.h"
#include "IO/BufferedByteReader.h"
#include "Utils.h"
#include "Concurrency/Utils.h"

#include "Debug/Logger.h"

namespace
{
	// REFACTOR: phase-level progress only. Per-track printing stays untouched (it slows loading down),
	// so this caller is used for load start, phase transitions and completion, nothing inside the loops.
	static inline Logger::LogCaller logger = Logger::GetCaller("MIDILoader");

	template <typename F>
	void WithBars(Progress* progress, std::vector<std::function<double()>> funcs, F&& func)
	{
		for (auto& f : funcs) progress->AddBar(f);
		func();
		progress->ClearBars();
	}

	// bounds-checked cursor over one track's bytes, should never overrun a track's end
	struct ByteCursor
	{
		const uint8_t* begin = nullptr;
		const uint8_t* p = nullptr;
		const uint8_t* end = nullptr;

		ByteCursor(const uint8_t* data, const uint8_t* dataEnd) : begin(data), p(data), end(dataEnd) {}

		bool AtEnd() const { return p >= end; }
		size_t Remaining() const { return static_cast<size_t>(end - p); }
		void Ensure(size_t) {}

		uint8_t Peek(size_t offset) const
		{
			return p + offset < end ? p[offset] : 0;
		}

		uint8_t Byte()
		{
			return p < end ? *p++ : 0;
		}

		void Advance(size_t count)
		{
			p = count >= Remaining() ? end : p + count;
		}

		void Retreat()
		{
			if (p > begin) --p;
		}

		void Skip(size_t count)
		{
			Advance(count);
		}

		uint32_t VLQ()
		{
			uint32_t value = 0;
			for (int i = 0; i < 4 && p < end; i++)
			{
				const uint8_t b = *p++;
				value = (value << 7) | (b & 0x7F);
				if ((b & 0x80) == 0) break;
			}
			return value;
		}
	};

	// The same cursor over a bounded track inside an ArchiveStream. It keeps a small window of
	// decoded bytes, so a multi-gigabyte track can be parsed without holding it in memory.
	struct StreamByteCursor
	{
		ArchiveStream* stream = nullptr;
		uint64_t remaining = 0;
		std::vector<uint8_t> buffer;
		size_t pos = 0;
		size_t len = 0;
		bool eof = false;

		StreamByteCursor(ArchiveStream* source, uint64_t length, size_t bufferSize = 256 * 1024)
			: stream(source), remaining(length), buffer(bufferSize) {}

		void Ensure(size_t count)
		{
			while (len - pos < count && remaining > 0 && !eof)
			{
				if (pos > 0)
				{
					const size_t left = len - pos;
					if (left > 0) std::memmove(buffer.data(), buffer.data() + pos, left);
					pos = 0;
					len = left;
				}

				const size_t want = (size_t)std::min<uint64_t>(remaining, buffer.size() - len);
				if (want == 0) break;
				const size_t got = stream != nullptr ? stream->Read(buffer.data() + len, want) : 0;
				if (got == 0)
				{
					eof = true;
					remaining = 0;
					break;
				}
				remaining -= got;
				len += got;
			}
		}

		bool AtEnd()
		{
			Ensure(1);
			return pos >= len;
		}

		size_t Remaining() const
		{
			return (len - pos) + (size_t)remaining;
		}

		uint8_t Peek(size_t offset)
		{
			Ensure(offset + 1);
			return pos + offset < len ? buffer[pos + offset] : 0;
		}

		uint8_t Byte()
		{
			Ensure(1);
			if (pos >= len) return 0;
			return buffer[pos++];
		}

		void Advance(size_t count)
		{
			while (count > 0)
			{
				Ensure(1);
				const size_t available = len - pos;
				if (available == 0) return;
				const size_t take = std::min(count, available);
				pos += take;
				count -= take;
			}
		}

		void Retreat()
		{
			if (pos > 0) --pos;
		}

		void Skip(size_t count)
		{
			Advance(count);
		}

		uint32_t VLQ()
		{
			uint32_t value = 0;
			for (int i = 0; i < 4 && !AtEnd(); i++)
			{
				const uint8_t b = Byte();
				value = (value << 7) | (b & 0x7F);
				if ((b & 0x80) == 0) break;
			}
			return value;
		}
	};

	std::filesystem::path Utf8Path(const std::string& utf8)
	{
		return std::filesystem::path(reinterpret_cast<const char8_t*>(utf8.c_str()));
	}

	// Destroying a joinable std::thread calls std::terminate, so every partial worker set must be
	// joined before an exception leaves the scope that owns it.
	void JoinWorkers(std::vector<std::thread>& workers)
	{
		for (std::thread& worker : workers)
			if (worker.joinable()) worker.join();
	}

	// Word-at-a-time FNV. Byte-at-a-time took long enough to notice on a multi-gigabyte track.
	uint64_t HashChunk(const uint8_t* data, size_t length)
	{
		uint64_t hash = 1469598103934665603ull ^ (uint64_t)length;
		size_t at = 0;
		for (; at + 8 <= length; at += 8)
		{
			uint64_t word = 0;
			std::memcpy(&word, data + at, 8);
			hash = (hash ^ word) * 1099511628211ull;
		}
		for (; at < length; at++)
			hash = (hash ^ data[at]) * 1099511628211ull;
		return hash;
	}

	// Three uint32 arrays per note are the dominant allocation, so this is how many notes a machine
	// with `bytes` of memory to spare can hold.
	constexpr uint64_t NOTE_BYTES = 3 * sizeof(uint32_t);
	uint64_t NoteCapacity(uint64_t bytes) { return bytes / NOTE_BYTES; }
}

MultithreadedMIDILoader::MultithreadedMIDILoader(const char* file) : AbstractMIDILoader(file)
{
	this->file = std::string(file);
	is = nullptr;
}

MultithreadedMIDILoader::MultithreadedMIDILoader(std::shared_ptr<InputStream> is)
	: MultithreadedMIDILoader("")
{
	this->is = is;
}

std::unique_ptr<MIDISequence> MultithreadedMIDILoader::Load(bool timeBasedLoading)
{
	running = true;
	tracksProcessed = 0;
	archiveDone = 0;
	archiveTotal = 0;
	decodeMs = 0;
	details = LoadDetails{};

	// REFACTOR: single start line per load (no per-track output), used to time the whole operation.
	const auto loadStart = std::chrono::steady_clock::now();
	logger.Info("Loading MIDI: {}", file.empty() ? std::string("<stream>") : file);

	// Every successful path returns through this, so one completion line covers mapped files,
	// extracted archives and streamed archives alike.
	auto finish = [&](std::unique_ptr<MIDISequence> result) -> std::unique_ptr<MIDISequence>
	{
		if (result)
			logger.Info("Finished loading {} in {:.1f} ms ({} notes, {} tracks)",
				file.empty() ? std::string("<stream>") : file,
				std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - loadStart).count(),
				result->notes, result->trackCount);
		return result;
	};

	if (!file.empty())
	{
		const std::filesystem::path path = Utf8Path(file);

		if (ArchiveLoader::IsArchive(path))
		{
			// A cheap census from the archive header: the MIDI entry's uncompressed size is known
			// before anything is decoded, so a file that cannot fit is refused now instead of after
			// minutes of decompression.
			uint64_t entryBytes = 0;
			{
				std::string censusError;
				for (const ArchiveLoader::EntryInfo& entry : ArchiveLoader::ListMidiEntries(path, &censusError))
					entryBytes = std::max(entryBytes, entry.size);
			}
			details.entryBytes = entryBytes;

			if (entryBytes > 0)
				SetName(("Decompressing " + Utils::FormatFilesize(entryBytes, 1) + "...").c_str());

			// A layered file can repeat the same compressed cycle tens of thousands of times.
			// Prove the whole repeated region byte-for-byte, then decode one cycle and multiply
			// its notes. Any failed check falls through to the complete walk below.
			if (deduplicateRepeatedTracks)
			{
				try
				{
					ArchiveLoader::RepeatedCycleInfo repeat;
					std::string proofError;
					auto provenStream = ArchiveLoader::OpenProvenRepeatStream(path, repeat, proofError);
					if (provenStream)
					{
						archiveTotal.store(provenStream->CompressedTotal(), std::memory_order_relaxed);
						const auto decodeStart = std::chrono::steady_clock::now();
						auto proven = LoadProvenRepeat(std::move(provenStream), repeat, timeBasedLoading);
						decodeMs += std::chrono::duration_cast<std::chrono::milliseconds>(
							std::chrono::steady_clock::now() - decodeStart).count();
						details.decodeMs = decodeMs;
						archiveDone.store(archiveTotal.load(std::memory_order_relaxed), std::memory_order_relaxed);
						if (proven)
						{
							std::cout << "  Proven notes: " << proven->notes << std::endl;
							return finish(std::move(proven));
						}
					}
				}
				catch (...)
				{
					// The proof only saves decoding; a failure must never prevent the full walk.
				}
			}

			// A MIDI can expand to far more than this machine has RAM, so a streamable archive
			// is parsed as it is produced instead of being decompressed into one buffer first.
			{
				std::string streamError;
				auto stream = ArchiveLoader::OpenStream(path, streamError, preferredArchiveEntry);
				if (stream) return finish(LoadStreamed(std::move(stream), timeBasedLoading));
			}

			// Not streamable, so the whole entry has to be decompressed into memory at once.
			if (entryBytes > ArchiveLoader::MemoryBudget())
				throw std::runtime_error("This archive holds a " + Utils::FormatFilesize(entryBytes, 1)
					+ " MIDI and cannot be decompressed in memory on this machine.");

			SetName("Decompressing archive...");
			AddBar([this]()
				{
					const uint64_t total = archiveTotal.load(std::memory_order_relaxed);
					return total > 0 ? (double)archiveDone.load(std::memory_order_relaxed) / (double)total : 0.0;
				});

			const auto decodeStart = std::chrono::steady_clock::now();
			ArchiveLoader::Result extracted = ArchiveLoader::Extract(path, &hasStopped, &archiveDone,
				&archiveTotal, preferredArchiveEntry);
			decodeMs += std::chrono::duration_cast<std::chrono::milliseconds>(
				std::chrono::steady_clock::now() - decodeStart).count();
			ClearBars();

			if (!running) return nullptr;
			if (!extracted.ok) throw std::runtime_error(extracted.error);

			std::cout << "Extracted \"" << extracted.entryName << "\" (" << extracted.data.size()
				<< " bytes)" << std::endl;
			ownedBytes = std::move(extracted.data);
			archiveDone.store(archiveTotal.load(std::memory_order_relaxed), std::memory_order_relaxed);
			return finish(LoadFromBytes(ownedBytes.data(), ownedBytes.size(), timeBasedLoading));
		}

		std::string mapError;
		mappedFile = std::make_unique<MappedFile>();
		if (mappedFile->Open(path, mapError))
		{
			mappedFile->Prefetch();
			return finish(LoadFromBytes(mappedFile->Data(), mappedFile->Size(), timeBasedLoading));
		}

		// Mapping can fail for unusual filesystems; read it once instead of giving up.
		std::cout << "Memory mapping failed (" << mapError << "), reading the file instead." << std::endl;
		mappedFile.reset();

		std::ifstream stream(path, std::ios::in | std::ios::binary);
		if (!stream.is_open()) throw std::runtime_error("Failed to open file");

		stream.seekg(0, std::ios::end);
		const std::streamoff fileSize = stream.tellg();
		stream.seekg(0, std::ios::beg);
		if (fileSize <= 0) throw std::runtime_error("The file is empty.");

		ownedBytes.resize((size_t)fileSize);
		stream.read(reinterpret_cast<char*>(ownedBytes.data()), fileSize);
		if (!stream) throw std::runtime_error("Failed to read file");

		return finish(LoadFromBytes(ownedBytes.data(), ownedBytes.size(), timeBasedLoading));
	}

	std::cout << "Loading stream" << std::endl;

	std::shared_ptr<std::ifstream> stream = is->GetStream();
	stream->clear();
	stream->seekg(0, std::ios::beg);
	ownedBytes.assign(std::istreambuf_iterator<char>(*stream), std::istreambuf_iterator<char>());
	if (ownedBytes.empty()) throw std::runtime_error("The stream is empty.");

	return finish(LoadFromBytes(ownedBytes.data(), ownedBytes.size(), timeBasedLoading));
}

std::unique_ptr<MIDISequence> MultithreadedMIDILoader::LoadFromMemory(const uint8_t* data, size_t dataSize,
	bool timeBasedLoading)
{
	running = true;
	tracksProcessed = 0;
	archiveDone = 0;
	archiveTotal = 0;
	decodeMs = 0;
	details = LoadDetails{};

	ownedBytes.assign(data, data + dataSize);
	return LoadFromBytes(ownedBytes.data(), ownedBytes.size(), timeBasedLoading);
}

std::unique_ptr<MIDISequence> MultithreadedMIDILoader::LoadFromBytes(const uint8_t* data, size_t dataSize,
	bool timeBasedLoading)
{
SetName("Loading MIDI File...");
	// REFACTOR: phase milestone (Debug, not Info) so it only shows in verbose/debug builds.
	logger.Debug("MIDI phase: parsing header ({} bytes)", dataSize);

#pragma region Header Parse
	if (dataSize < 14 || ToInt(const_cast<uint8_t*>(data)) != 0x4D546864)
		throw std::runtime_error("Invalid header");
	if (ToInt(const_cast<uint8_t*>(data + 4)) != 6)
		throw std::runtime_error("Invalid header length");

	uint8_t* hdrP = const_cast<uint8_t*>(data + 8);
	const uint16_t format = ToShort(hdrP); hdrP += 2;
	const uint16_t tracks = ToShort(hdrP); hdrP += 2;
	const uint16_t resolution = ToShort(hdrP);
	(void)format;
	logger.Debug("MIDI phase: header parsed ({} tracks, resolution {})", tracks, resolution);
#pragma endregion

#pragma region Sequential Track Ingestion

	std::vector<RawTrackChunk> rawChunks;
	rawChunks.reserve(tracks);

	{
		uint16_t i = 0;

		const auto& progress = [this, &i, tracks]() { return (double)i / (double)tracks; };
		AddBar(progress);

		size_t offset = 14;
		for (; i < tracks; ++i)
		{
			SetName((std::string("Indexing track ") + std::to_string(i + 1) + "/" + std::to_string(tracks)).c_str());

			if (!running) { ClearBars(); return nullptr; }
			
			// some writers pad between chunks; find the next MTrk instead of assuming
			while (offset + 8 <= dataSize && std::memcmp(data + offset, "MTrk", 4) != 0) offset++;
			if (offset + 8 > dataSize) break;

			size_t trackLength = (size_t)ToInt(const_cast<uint8_t*>(data + offset + 4));
			const size_t start = offset + 8;
			if (start + trackLength > dataSize)
			{
				logger.Warn("  Track {} is shorter than its header says; reading to the end.", i + 1);
				trackLength = dataSize - start;
			}

			RawTrackChunk chunk;
			chunk.data = data + start;
			chunk.length = trackLength;
			chunk.index = i;
			rawChunks.push_back(chunk);

			offset = start + trackLength;
		}

		ClearBars();
	}
	

#pragma endregion

#pragma region Parallel Track Parsing
	const size_t trackCount = rawChunks.size();
	std::vector<ParsedTrack> parsedTrackResults(trackCount);
	std::atomic<size_t> processedTracks{ 0 };

	logger.Debug("MIDI phase: parsing {} track(s)", trackCount);

	// Layered DeDupe. Files that repeat a layer store the same track chunk twice; decoding it
	// again is pure waste. Each distinct chunk is parsed once and copied for its repeats, so the
	// repeats are still loaded as notes (the song is unchanged) but never decoded twice.
	std::vector<size_t> parsedOrigin(trackCount);
	for (size_t i = 0; i < trackCount; i++)
		parsedOrigin[i] = i;

	size_t uniqueTrackCount = trackCount;

	if (deduplicateRepeatedTracks && trackCount > 1)
	{
		// Only tracks of the same byte length can be exact repeats. Grouping by length first
		// means an ordinary MIDI hashes almost nothing.
		std::unordered_map<size_t, std::vector<size_t>> byLength;
		byLength.reserve(trackCount);
		for (size_t i = 0; i < trackCount; i++)
			byLength[rawChunks[i].length].push_back(i);

		std::unordered_map<uint64_t, std::vector<size_t>> byHash;
		byHash.reserve(trackCount);

		for (const auto& [length, members] : byLength)
		{
			if (members.size() < 2) continue;

			for (size_t i : members)
			{
				const RawTrackChunk& chunk = rawChunks[i];
				std::vector<size_t>& bucket = byHash[HashChunk(chunk.data, chunk.length)];

				bool duplicate = false;
				for (size_t candidate : bucket)
				{
					const RawTrackChunk& earlier = rawChunks[candidate];
					if (chunk.length == 0 || std::memcmp(earlier.data, chunk.data, chunk.length) == 0)
					{
						parsedOrigin[i] = candidate;
						uniqueTrackCount--;
						duplicate = true;
						break;
					}
				}

				if (!duplicate) bucket.push_back(i);
			}
		}

		if (uniqueTrackCount < trackCount)
			std::cout << "  Layered DeDupe: " << (trackCount - uniqueTrackCount)
				<< " repeated track(s) will not be decoded again" << std::endl;
	}


	if (trackCount > 0)
	{
		unsigned int hardwareThreads = std::thread::hardware_concurrency();
		if (hardwareThreads == 0) hardwareThreads = 16;
		size_t limit = hardwareThreads;

		const size_t bytesPerTrack = trackCount ? dataSize / trackCount : 0;
		if (trackCount > 256 && bytesPerTrack < 4096)
			limit = 1;

		if (workerLimit > 0) limit = std::min(limit, workerLimit);

		const size_t numThreads = std::min<size_t>(trackCount, limit);

		AddBar([&]()
			{
				return uniqueTrackCount == 0 ? 1.0
					: (double)processedTracks.load(std::memory_order_relaxed) / (double)uniqueTrackCount;
			});

		std::atomic<size_t> nextTrack{ 0 };
		std::vector<std::thread> workers;
		workers.reserve(numThreads);

		try
		{
			for (size_t workerIdx = 0; workerIdx < numThreads; workerIdx++)
			{
				workers.emplace_back([this, &rawChunks, &parsedTrackResults, &parsedOrigin, &nextTrack, trackCount]()
					{
						const size_t BLOCK = trackCount > 2048 ? 32 : 1;
						size_t start;
						while ((start = nextTrack.fetch_add(BLOCK, std::memory_order_relaxed)) < trackCount)
						{
							const size_t end = std::min(trackCount, start + BLOCK);
							for (size_t idx = start; idx < end; idx++)
							{
								if (!running) break;
								// A repeat is filled in from its origin once every original has been parsed.
								if (parsedOrigin[idx] != idx) continue;
								parsedTrackResults[idx] = ParseTrackData(rawChunks[idx],
									rawChunks[idx].length > (256ull << 20));
								tracksProcessed.fetch_add(1, std::memory_order_relaxed);
							}
						}
					});
			}
		}
		catch (...)
		{
			running = false;
			for (auto& worker : workers)
			{
				if (worker.joinable()) worker.join();
			}
			ClearBars();
			throw;
		}

		for (auto& worker : workers)
		{
			if (worker.joinable()) worker.join();
		}

		ClearBars();
	}

	if (!running) return nullptr;

	// A repeat shares its origin's parsed notes, so it is counted instead of copied. Assemble
	// decides whether the repeats can be materialised or only counted.
	std::vector<uint32_t> repeatsOf(trackCount, 0);
	for (size_t i = 0; i < trackCount; i++)
		repeatsOf[parsedOrigin[i]]++;

	std::vector<ParsedTrack> uniqueTracks;
	uniqueTracks.reserve(trackCount);
	for (size_t i = 0; i < trackCount; i++)
	{
		if (parsedOrigin[i] != i) continue;

		ParsedTrack track = std::move(parsedTrackResults[i]);
		track.multiplicity = repeatsOf[i];
		uniqueTracks.push_back(std::move(track));
	}
#pragma endregion


	return Assemble(uniqueTracks, tracks, resolution, timeBasedLoading);
}

std::unique_ptr<MIDISequence> MultithreadedMIDILoader::Assemble(std::vector<ParsedTrack>& parsedTrackResults,
	uint16_t declaredTracks, uint16_t resolution, bool timeBasedLoading)
{
#pragma region Sequential Assembly

	seq = std::make_unique<MIDISequence>("TODO");
	seq->trackCount = declaredTracks;
	seq->resolution = resolution;

		// A layered file repeats one track chunk tens of thousands of times, and every repeat holds
	// exactly the same notes. Repeats are counted, and expanded into the merge only when the
	// expanded stored set and its merged copy both fit; otherwise one copy is merged and the note
	// count still reports the whole song (the counter scales to it), which is what the proven-cycle
	// path does for archives.
	auto originalPerCopy = [](const ParsedTrack& track) -> uint64_t
		{
			return (uint64_t)track.notes.Size() + track.repeatedNotes;
		};

	uint64_t expandedStored = 0;
	uint64_t trackInstances = 0;
	for (const ParsedTrack& track : parsedTrackResults)
	{
		expandedStored += (uint64_t)track.notes.Size() * track.multiplicity;
		trackInstances += track.multiplicity;
	}

	// The merge holds the track copies and the merged note arrays at the same time. Repeated
	// note-ons collapsed while parsing are already counted in repeatedNotes, so the decision uses
	// the notes that are really stored, not the huge original count.
	const bool expandRepeats = expandedStored <= NoteCapacity(ArchiveLoader::MemoryBudget()) / 2;

	// Tracks that differ only in their name are still the same music. The chunk hash above only
	// folds byte-identical tracks, so this catches the rest - and it runs only when the notes
	// cannot all be materialised anyway, so an ordinary file never merges two real tracks.
	if (!expandRepeats && parsedTrackResults.size() > 1)
		MergeNoteIdenticalTracks(parsedTrackResults);

	uint64_t uniqueStored = 0;
	uint64_t uniqueOriginal = 0;
	uint64_t expandedOriginal = 0;
	for (const ParsedTrack& track : parsedTrackResults)
	{
		uniqueStored += track.notes.Size();
		uniqueOriginal += originalPerCopy(track);
		expandedOriginal += originalPerCopy(track) * track.multiplicity;
	}
	seq->notes = (long long)expandedOriginal;

	const size_t materializedNotes = (size_t)(expandRepeats ? expandedStored : uniqueStored);
	seq->storedNotes = materializedNotes;

	size_t keptTracks = 0;
	for (const ParsedTrack& track : parsedTrackResults)
		if (!track.notes.Empty())
			keptTracks++;

	details.totalNotes = expandedOriginal;
	details.uniqueNotes = uniqueOriginal;
	details.storedNotes = materializedNotes;
	details.repeatedTracks = (uint32_t)(trackInstances > keptTracks ? trackInstances - keptTracks : 0);
	details.mergeBytes = (uint64_t)materializedNotes * NOTE_BYTES;
	details.decodeMs = decodeMs;

	if (!expandRepeats && expandedStored != uniqueStored)
		std::cout << "  Layered DeDupe: " << expandedStored
			<< " stored notes do not fit in memory, so each repeated track is merged once." << std::endl;

	std::vector<int> illegalTracks{};
	
	int noteTrackIdx = 0;
	int trackIdx = 0;

	std::vector<NoteSequence> notesToMerge;
	notesToMerge.reserve((size_t)declaredTracks);

	std::vector<std::vector<MIDIMessageEvent>> eventsToMerge;
	eventsToMerge.reserve((size_t)declaredTracks);

	for (auto& trackRes : parsedTrackResults)
	{
		if (!running) return std::move(seq);
		seq->length = std::max(seq->length, trackRes.length);

		if (trackRes.multiChannel)
			illegalTracks.push_back(trackIdx);

		if (!trackRes.notes.Empty())
		{
			const uint32_t copies = expandRepeats ? trackRes.multiplicity : 1;
			const uint64_t originalTotal = originalPerCopy(trackRes) * trackRes.multiplicity;

			const uint32_t trackMask = NOTE_TRACK_MASK << NOTE_TRACK_BIT_IDX;
			for (uint32_t& packed : trackRes.notes.packed)
				packed = (packed & ~trackMask)
				| ((noteTrackIdx & NOTE_TRACK_MASK) << NOTE_TRACK_BIT_IDX);

			// Copies are materialised, so each one already counts as its own track here.
			seq->noteTrackMultiplicity.push_back(expandRepeats ? 1u : trackRes.multiplicity);
			seq->noteTrackOriginalNotes.push_back(originalTotal);
			seq->noteTrackNames.push_back(trackRes.name);
			noteTrackIdx++;

			if (copies > 1)
				notesToMerge.insert(notesToMerge.end(), copies - 1, trackRes.notes);
			notesToMerge.push_back(std::move(trackRes.notes));
		}

		if (!trackRes.messages.empty())
		{
			eventsToMerge.push_back(std::move(trackRes.messages));
		}

		if (!trackRes.tempos.empty())
		{
			seq->tempos.insert(seq->tempos.end(), trackRes.tempos.begin(), trackRes.tempos.end());
		}

		if (!trackRes.timeSignatures.empty())
		{
			seq->timeSignatures.insert(seq->timeSignatures.end(), trackRes.timeSignatures.begin(), trackRes.timeSignatures.end());
		}
		else
		{
			seq->timeSignatures.emplace_back(0, 4, 4);
		}

		trackIdx++;
	}
#pragma endregion

#pragma region Post-processing & Merging
	seq->noteTrackCount = noteTrackIdx;
	std::cout << "\nLoaded all tracks, sorting tempo events." << std::endl;
	SetName("Starting event preprocessing");
	auto& tempos = seq->tempos;
	auto& timeSignatures = seq->timeSignatures;
	std::sort(std::execution::par_unseq, tempos.begin(), tempos.end(), [](auto& a, auto& b) { return a.tick < b.tick; });
	std::sort(std::execution::par_unseq, timeSignatures.begin(), timeSignatures.end(), [](auto& a, auto& b) { return a.tick < b.tick; });

	// handle edge cases for tempos
	if (tempos.empty())
	{
		tempos.emplace_back(0, 120.0);
	}
	else if (tempos.front().tick > 0)
	{
		tempos.insert(tempos.begin(), TempoEvent(0, 120.0));
	}

	if (timeSignatures.empty())
	{
		timeSignatures.emplace_back(0, 4, 4);
	}
	else if (timeSignatures.front().tick > 0)
	{
		timeSignatures.insert(timeSignatures.begin(), TimeSignatureEvent(0, 4, 4));
	}

	logger.Info("  Parsing finished! Merging events...");

	std::vector<MIDIMessageEvent> mergedEvents;

	{
		// didn't know we could use AND define enums in local scopes, the more you know lol
		enum
		{
			Notes,
			Events
		} mergeStage = Notes;

		size_t total = 0;
		// notesProcessed is atomic because the merge function can be called from multiple threads,
		// but eventsProcessed is not because the merge function is called from a single thread.
		std::atomic<size_t> notesProcessed{ 0 };
		std::size_t eventsProcessed = 0;

		WithBars(this,
			{
				[&]()
				{
					double processed = (double)(mergeStage == Notes ? notesProcessed.load() : eventsProcessed);
					return processed / (double)total;
				}
			},
			[&]()
			{
				SetName("Merging notes...");
				total = materializedNotes;
				const auto mergeStart = std::chrono::steady_clock::now();
				size_t deduplicatedNotes = 0;
				seq->mergedNotes = SequenceFuncs::WindowedMergeAndDistribute(
					std::move(notesToMerge), &notesProcessed, &deduplicatedNotes);
				details.mergeMs = std::chrono::duration_cast<std::chrono::milliseconds>(
					std::chrono::steady_clock::now() - mergeStart).count();
				notesToMerge.clear();

				size_t actualStored = 0;
				for (const NoteSequence& notes : seq->mergedNotes)
					actualStored += notes.Size();
				seq->storedNotes = actualStored;
				details.storedNotes = actualStored;
				details.mergeBytes = (uint64_t)actualStored * NOTE_BYTES;
				if (deduplicatedNotes > 0)
					std::cout << "  DeDupe: " << deduplicatedNotes << " identical note(s) kept once" << std::endl;

				total = 0;
				SetName("Merging events...");
				for (const std::vector<MIDIMessageEvent>& evs : eventsToMerge)
					total += evs.size();
				mergedEvents = SequenceFuncs::FlattenSequence(std::move(eventsToMerge), &eventsProcessed);
			});
	}
	
	if (!running) return nullptr;

	// Count how many stored notes each note track kept after the merge. The counter uses this
	// with noteTrackOriginalNotes to give every stored note its real share of the song.
	seq->noteTrackStoredNotes.assign((size_t)seq->noteTrackCount, 0);
	for (const NoteSequence& notes : seq->mergedNotes)
	{
		for (size_t i = 0; i < notes.Size(); ++i)
		{
			const uint16_t track = notes.GetTrack(i);
			if (track < seq->noteTrackStoredNotes.size())
				seq->noteTrackStoredNotes[track]++;
		}
	}

	std::cout << "  Finishing up" << std::endl;
	SetName("Finishing up...");
	seq->mergedEvents = std::move(mergedEvents);

	if (edo31Tuning)
	{
		// The notes and events stay as written (MIDI note numbers are 31-EDO steps), so the
		// renderers show the song across its keys; the audio engines map each message to the
		// three tuned lanes as they send it (see MIDI/EDO31Tuning.h).
		logger.Info("31-EDO tuning on: notes are 31-EDO steps, mapped to three tuned lanes for audio");
		seq->edo31Tuned = true;
	}

	SetName("Building tempo map...");
	seq->tempoMap = std::make_unique<TempoMap>();
	seq->tempoMap->RebuildTempoMap(seq.get());

	if (!running) return nullptr;

#pragma region Time-based loading if enabled
	if (timeBasedLoading)
	{
		std::cout << "Applying tempo events..." << std::endl;
		std::cout << "  Processing notes" << std::endl;
		TempoMap* tempoMap = seq->GetTempoMap();
		for (auto& notes : seq->mergedNotes)
		{
			SequenceFuncs::ApplyTempoEvents(seq->resolution, tempoMap, notes);
		}
		std::cout << "  Processing events" << std::endl;
		SequenceFuncs::ApplyTempoEvents(seq->resolution, tempoMap, seq->mergedEvents);
		SequenceFuncs::ApplyTempoEvents(seq->resolution, tempoMap, seq->timeSignatures);
	}
	seq->timeBased = timeBasedLoading;
#pragma endregion

	SetName("Indexing note blocks...");

	size_t blockProgress = 0;
	const auto indexStart = std::chrono::steady_clock::now();
	WithBars(this,
		{ [&]() { return materializedNotes > 0 ? (double)blockProgress / (double)materializedNotes : 0.0; } },
		[&]()
		{
			std::array<std::vector<NoteBlock>, MIDI_KEYS> noteBlockArray{};

			size_t key = 0;
			for (const NoteSequence& notes : seq->mergedNotes)
			{
				if (!running) return;

				std::vector<NoteBlock> blocks{};
				blocks.reserve((notes.Size() + NOTE_BLOCK_SIZE - 1) / NOTE_BLOCK_SIZE);

				uint32_t blockMin = (uint32_t)(-1); // funny underflow hack
				uint32_t blockMax = 0;

				for (size_t i = 0; i < notes.Size(); ++i)
				{
					if (!running) return;

					uint32_t tick = notes.tick[i];
					uint32_t tickEnd = tick + notes.gate[i];

					blockMin = std::min(blockMin, tick);
					blockMax = std::max(blockMax, tickEnd);

					++blockProgress;

					if ((i + 1) % NOTE_BLOCK_SIZE == 0)
					{
						blocks.emplace_back(blockMin, blockMax);
						blockMin = (uint32_t)(-1);
						blockMax = 0;
					}
				}

				if (notes.Size() % NOTE_BLOCK_SIZE != 0)
				{
					blocks.emplace_back(blockMin, blockMax);
				}

				noteBlockArray[key++] = std::move(blocks);
			}
			seq->noteBlocks = std::move(noteBlockArray);
		});

	details.indexMs = std::chrono::duration_cast<std::chrono::milliseconds>(
		std::chrono::steady_clock::now() - indexStart).count();

	if (!running) return nullptr;

	SetName("Done!");
	std::cout << "MIDI has successfully loaded." << std::endl;
	std::cout << "  " << seq->tempos.size() << " Tempo events" << std::endl;
	std::cout << "  " << seq->timeSignatures.size() << " Time signature events" << std::endl;
	std::cout << "  Notes: " << seq->notes << std::endl;
	std::cout << "  Duration: " << seq->CalcLengthMilliseconds() << "ms" << std::endl;

	if (!illegalTracks.empty())
	{
		std::cout << "  Note events with different channel was mixed in Track ";
		for (int i = 0; i < illegalTracks.size(); i++)
		{
			if (i != 0)
			{
				std::cout << ((i == illegalTracks.size() - 1) ? " and " : ", ");
			}
			std::cout << illegalTracks[i];
		}
		std::cout << ". This means this MIDI can't be loaded in Domino :(" << std::endl;
	}

#pragma endregion
	return std::move(seq);
}


std::unique_ptr<MIDISequence> MultithreadedMIDILoader::LoadStreamed(std::unique_ptr<ArchiveStream> stream,
	bool timeBasedLoading)
{
	running = true;
	tracksProcessed = 0;
	archiveDone = 0;
	archiveTotal = stream->CompressedTotal();

	SetName("Decompressing archive...");
	AddBar([this]()
		{
			const uint64_t total = archiveTotal.load(std::memory_order_relaxed);
			return total > 0 ? (double)archiveDone.load(std::memory_order_relaxed) / (double)total : 0.0;
		});

	auto readExact = [&](uint8_t* out, size_t size)
		{
			const auto readStart = std::chrono::steady_clock::now();
			size_t got = 0;
			while (got < size)
			{
				const size_t n = stream->Read(out + got, size - got);
				if (n == 0) break;
				got += n;
			}
			decodeMs += std::chrono::duration_cast<std::chrono::milliseconds>(
				std::chrono::steady_clock::now() - readStart).count();
			archiveDone.store(stream->CompressedRead(), std::memory_order_relaxed);
			return got;
		};

	uint8_t header[14]{};
	if (readExact(header, sizeof(header)) != sizeof(header) || std::memcmp(header, "MThd", 4) != 0)
		throw std::runtime_error("Invalid header");
	if (ToInt(header + 4) != 6)
		throw std::runtime_error("Invalid header length");

	uint8_t* headerCur = header + 8;
	const uint16_t format = ToShort(headerCur); headerCur += 2;
	const uint16_t declaredTracks = ToShort(headerCur); headerCur += 2;
	const uint16_t resolution = ToShort(headerCur);
	(void)format;
	logger.Debug("MIDI phase: header parsed ({} tracks, resolution {})", declaredTracks, resolution);
	logger.Debug("MIDI phase: parsing {} track(s)", declaredTracks);

	// Streaming removes the archive byte ceiling, but the note store still has to fit: refuse a file
	// that cannot hold its notes instead of growing until the process runs out of memory.
	const uint64_t memoryBudget = ArchiveLoader::MemoryBudget();
	const uint64_t noteBudget = NoteCapacity(memoryBudget);

	struct SeenTrack
	{
		uint64_t hash = 0;
		size_t length = 0;
		size_t parsedIndex = 0;
		uint32_t multiplicity = 1;
	};

	std::vector<SeenTrack> seen;
	seen.reserve(declaredTracks);
	std::vector<ParsedTrack> parsed;

	std::atomic<uint64_t> storedNotes{ 0 };
	std::atomic<uint64_t> inFlightPossible{ 0 };
	std::atomic<bool> budgetExceeded{ false };
	std::atomic<uint64_t> budgetNotes{ 0 };
	std::exception_ptr workerError;

	struct ParseJob
	{
		std::vector<uint8_t> chunk;
		size_t parsedIndex = 0;
		uint64_t possibleNotes = 0;
		bool collapse = false;
	};

	std::mutex queueMutex;
	std::condition_variable queueReady;
	std::condition_variable queueSpace;
	std::deque<ParseJob> queue;
	uint64_t queuedBytes = 0;
	bool readingDone = false;
	constexpr uint64_t MAX_QUEUED_BYTES = 64ull << 20;

	unsigned hardwareThreads = std::thread::hardware_concurrency();
	if (hardwareThreads == 0) hardwareThreads = 8;
#ifdef _DEBUG
	// The debug CRT serializes heap allocations; worker parsing made this slower than one thread.
	hardwareThreads = 1;
#endif
	size_t workerCount = std::max<size_t>(1,
		std::min<size_t>(hardwareThreads, declaredTracks ? declaredTracks : 1));
	if (workerLimit > 0) workerCount = std::min(workerCount, workerLimit);

	auto parseWorker = [&]()
		{
			for (;;)
			{
				ParseJob job;
				{
					std::unique_lock<std::mutex> lock(queueMutex);
					queueReady.wait(lock, [&]() { return !queue.empty() || readingDone || !running; });
					if (queue.empty())
					{
						if (readingDone || !running) return;
						continue;
					}
					job = std::move(queue.front());
					queue.pop_front();
					queuedBytes -= job.chunk.size();
					queueSpace.notify_one();
				}

				if (!running) return;

				try
				{
					RawTrackChunk raw{ job.chunk.data(), job.chunk.size(), job.parsedIndex };
					ParsedTrack track = ParseTrackData(raw, job.collapse);
					const uint64_t actualNotes = track.notes.Size();
					storedNotes.fetch_add(actualNotes, std::memory_order_relaxed);
					inFlightPossible.fetch_sub(job.possibleNotes, std::memory_order_relaxed);
					const uint64_t totalNotes = storedNotes.load(std::memory_order_relaxed);
					if (totalNotes > noteBudget)
					{
						budgetNotes.store(totalNotes, std::memory_order_relaxed);
						budgetExceeded.store(true, std::memory_order_relaxed);
						running = false;
						queueReady.notify_all();
						queueSpace.notify_all();
						return;
					}
					parsed[job.parsedIndex] = std::move(track);
					tracksProcessed.fetch_add(1, std::memory_order_relaxed);
				}
				catch (...)
				{
					{
						std::lock_guard<std::mutex> lock(queueMutex);
						if (!workerError) workerError = std::current_exception();
					}
					running = false;
					queueReady.notify_all();
					queueSpace.notify_all();
					return;
				}
			}
		};

	std::vector<std::thread> parseWorkers;
	parseWorkers.reserve(workerCount);
	try
	{
		for (size_t worker = 0; worker < workerCount; worker++)
			parseWorkers.emplace_back(parseWorker);
	}
	catch (...)
	{
		// Wake and join any workers that did start before reporting the startup failure.
		{
			std::lock_guard<std::mutex> lock(queueMutex);
			readingDone = true;
		}
		running = false;
		queueReady.notify_all();
		queueSpace.notify_all();
		JoinWorkers(parseWorkers);
		throw;
	}

	auto enqueue = [&](ParseJob&& job) -> bool
		{
			const size_t bytes = job.chunk.size();
			std::unique_lock<std::mutex> lock(queueMutex);
			queueSpace.wait(lock, [&]()
				{
					return !running || queue.empty() || queuedBytes + bytes <= MAX_QUEUED_BYTES;
				});
			if (!running) return false;
			queuedBytes += bytes;
			queue.push_back(std::move(job));
			queueReady.notify_one();
			return true;
		};

	std::exception_ptr readError;
	try
	{
		size_t index = 0;
		for (; index < declaredTracks && running; index++)
		{
			uint32_t window = 0;
			bool found = false;
			uint8_t byte = 0;
			while (readExact(&byte, 1) == 1)
			{
				window = (window << 8) | byte;
				if (window == 0x4D54726Bu)
				{
					found = true;
					break;
				}
			}
			if (!found) break;

			uint8_t lengthBytes[4]{};
			if (readExact(lengthBytes, 4) != 4) break;
			const uint64_t length = ToInt(lengthBytes);

			// One track is held at a time, but it still has to fit in the space the platform can give.
			if (length > memoryBudget)
				throw std::runtime_error("A track inside this archive is larger than Comet can buffer in memory on this machine.");

			// Note-ons and note-offs take at least six bytes together, so this bounds what the
			// track can contribute before any of it is read, including tracks already queued.
			// A huge track is parsed with repeat collapse, so its real stored count is checked
			// after parsing instead of refusing it up front.
			const bool hugeTrack = length > (256ull << 20);
			const uint64_t possibleNotes = hugeTrack ? 0 : length / 6 + 1;
			const uint64_t plannedNotes = storedNotes.load(std::memory_order_relaxed)
				+ inFlightPossible.load(std::memory_order_relaxed) + possibleNotes;
			if (plannedNotes > noteBudget)
			{
				budgetNotes.store(plannedNotes, std::memory_order_relaxed);
				budgetExceeded.store(true, std::memory_order_relaxed);
				running = false;
				break;
			}

			std::vector<uint8_t> chunk((size_t)length, 0);
			const size_t got = readExact(chunk.data(), chunk.size());
			chunk.resize(got);

			const uint64_t hash = HashChunk(chunk.data(), got);

			bool duplicate = false;
			for (SeenTrack& entry : seen)
			{
				if (entry.hash != hash || entry.length != got) continue;
				entry.multiplicity++;
				duplicate = true;
				break;
			}
			if (duplicate) continue;

			const size_t parsedIndex = parsed.size();
			parsed.emplace_back();
			seen.push_back({ hash, got, parsedIndex, 1 });
			inFlightPossible.fetch_add(possibleNotes, std::memory_order_relaxed);

			ParseJob job;
			job.parsedIndex = parsedIndex;
			job.possibleNotes = possibleNotes;
			job.collapse = hugeTrack;
			job.chunk = std::move(chunk);
			if (!enqueue(std::move(job))) break;
		}
	}
	catch (...)
	{
		readError = std::current_exception();
		running = false;
	}

	{
		std::lock_guard<std::mutex> lock(queueMutex);
		readingDone = true;
	}
	queueReady.notify_all();
	queueSpace.notify_all();
	JoinWorkers(parseWorkers);

	if (readError) std::rethrow_exception(readError);
	if (budgetExceeded.load(std::memory_order_relaxed))
		throw std::runtime_error("This archive expands to more notes than Comet can hold in memory on this machine.");
	if (workerError) std::rethrow_exception(workerError);

	ClearBars();
	if (!running) return nullptr;

	uint64_t repeatedTracks = 0;
	for (const SeenTrack& entry : seen)
		if (entry.multiplicity > 1) repeatedTracks += entry.multiplicity - 1;
	if (repeatedTracks > 0)
		std::cout << "  Layered DeDupe: " << repeatedTracks
			<< " repeated track(s) will not be decoded again" << std::endl;

	// A repeat shares its origin's parsed notes; Assemble counts it and expands it only when the
	// whole set fits.
	std::vector<ParsedTrack> parsedTrackResults;
	parsedTrackResults.reserve(seen.size());
	for (const SeenTrack& entry : seen)
	{
		ParsedTrack track = std::move(parsed[entry.parsedIndex]);
		track.multiplicity = entry.multiplicity;
		parsedTrackResults.push_back(std::move(track));
	}

	return Assemble(parsedTrackResults, declaredTracks, resolution, timeBasedLoading);
}

std::unique_ptr<MIDISequence> MultithreadedMIDILoader::LoadProvenRepeat(
	std::unique_ptr<ArchiveStream> stream, const ArchiveLoader::RepeatedCycleInfo& repeat,
	bool timeBasedLoading)
{
	std::vector<ParsedTrack> tracks;
	uint16_t resolution = 480;

	if (!repeat.preambleMidi.empty())
	{
		const uint8_t* data = repeat.preambleMidi.data();
		const size_t size = repeat.preambleMidi.size();
		if (size < 14 || ToInt(const_cast<uint8_t*>(data)) != 0x4D546864)
			throw std::runtime_error("Invalid repeat preamble header");
		if (ToInt(const_cast<uint8_t*>(data + 4)) != 6)
			throw std::runtime_error("Invalid repeat preamble header length");
		resolution = (uint16_t)(((uint16_t)data[12] << 8) | (uint16_t)data[13]);

		size_t offset = 14;
		size_t trackIndex = 0;
		while (offset + 8 <= size)
		{
			if (std::memcmp(data + offset, "MTrk", 4) != 0)
			{
				offset++;
				continue;
			}

			size_t length = (size_t)ToInt(const_cast<uint8_t*>(data + offset + 4));
			const size_t start = offset + 8;
			if (start + length > size) length = size - start;
			RawTrackChunk chunk{ data + start, length, trackIndex++ };
			tracks.push_back(ParseTrackData(chunk, false));
			offset = start + length;
		}
	}

	size_t preambleNoteTracks = 0;
	uint64_t prefixNotes = 0;
	for (const ParsedTrack& track : tracks)
	{
		if (!track.notes.Empty())
		{
			preambleNoteTracks++;
			prefixNotes += (uint64_t)track.notes.Size() + track.repeatedNotes;
		}
	}

	auto readExact = [&](uint8_t* out, size_t count) -> size_t
		{
			size_t got = 0;
			while (got < count)
			{
				const size_t n = stream->Read(out + got, count - got);
				if (n == 0) break;
				got += n;
			}
			return got;
		};

	// The proven stream is the preamble MIDI followed by the decompressed cycle track.
	if (!repeat.preambleMidi.empty())
	{
		std::vector<uint8_t> skip(std::min<size_t>(repeat.preambleMidi.size(), 1u << 20));
		size_t left = repeat.preambleMidi.size();
		while (left > 0)
		{
			const size_t block = std::min(left, skip.size());
			if (readExact(skip.data(), block) != block)
				throw std::runtime_error("The repeat preamble stream is incomplete.");
			left -= block;
		}
	}

	uint32_t window = 0;
	bool found = false;
	uint8_t byte = 0;
	while (readExact(&byte, 1) == 1)
	{
		window = (window << 8) | byte;
		if (window == 0x4D54726Bu)
		{
			found = true;
			break;
		}
	}
	if (!found)
		throw std::runtime_error("The repeated cycle track was not found.");

	uint8_t lengthBytes[4]{};
	if (readExact(lengthBytes, 4) != 4)
		throw std::runtime_error("The repeated cycle track header is incomplete.");
	const uint64_t trackLength = ToInt(lengthBytes);

	StreamByteCursor cursor(stream.get(), trackLength);
	const size_t reserveCount = std::min<size_t>((size_t)trackLength / 8 + 16, size_t(1) << 20);
	ParsedTrack cycleTrack = ParseTrackDataImpl(cursor, tracks.size(), true, reserveCount);
	tracks.push_back(std::move(cycleTrack));

	if (!stream->Ok())
		throw std::runtime_error("The repeated cycle stream is damaged.");

	auto proven = Assemble(tracks, repeat.declaredTracks, resolution, timeBasedLoading);
	if (!proven)
		return nullptr;

	const long long cycleNotes = proven->notes - (long long)prefixNotes;
	if (cycleNotes > 0)
		proven->notes = (long long)prefixNotes + cycleNotes * (long long)repeat.cycles;

	// Only the cycle tracks repeat. The preamble tracks stand for one copy.
	for (size_t track = preambleNoteTracks; track < proven->noteTrackOriginalNotes.size(); ++track)
		proven->noteTrackOriginalNotes[track] *= repeat.cycles;
	for (size_t track = preambleNoteTracks; track < proven->noteTrackMultiplicity.size(); ++track)
		proven->noteTrackMultiplicity[track] = (uint32_t)std::min<uint64_t>(
			(uint64_t)proven->noteTrackMultiplicity[track] * repeat.cycles, UINT32_MAX);

	proven->trackCount = repeat.declaredTracks;
	details.totalNotes = (uint64_t)proven->notes;
	details.storedNotes = proven->storedNotes;
	details.mergeBytes = (uint64_t)proven->storedNotes * NOTE_BYTES;
	details.repeatedTracks = (uint32_t)(repeat.cycles > 0 ? repeat.cycles - 1 : 0);
	return proven;
}

uint64_t MultithreadedMIDILoader::MergeNoteIdenticalTracks(std::vector<ParsedTrack>& tracks)
{
	// Everything that decides how a note sounds: the packed word without the track index.
	constexpr uint32_t NOTE_DATA_MASK = (1u << NOTE_TRACK_BIT_IDX) - 1;

	// Only note-only tracks are merged. One that carries its own controller, tempo or
	// time-signature events is not the same music as another just because the notes match.
	auto isPureNoteTrack = [](const ParsedTrack& track)
		{
			return track.messages.empty() && track.tempos.empty() && track.timeSignatures.empty();
		};

	std::unordered_map<uint64_t, std::vector<size_t>> byHash;
	byHash.reserve(tracks.size());

	uint64_t keptNotes = 0;

	for (size_t i = 0; i < tracks.size(); ++i)
	{
		ParsedTrack& track = tracks[i];

		if (track.notes.Empty())
			continue;

		if (!isPureNoteTrack(track))
		{
			keptNotes += track.notes.Size();
			continue;
		}

		const NoteSequence& notes = track.notes;

		uint64_t hash = 1469598103934665603ull ^ (uint64_t)notes.Size();
		hash = (hash ^ track.repeatedNotes) * 1099511628211ull;
		for (size_t n = 0; n < notes.Size(); ++n)
		{
			hash = (hash ^ notes.tick[n]) * 1099511628211ull;
			hash = (hash ^ notes.gate[n]) * 1099511628211ull;
			hash = (hash ^ (notes.packed[n] & NOTE_DATA_MASK)) * 1099511628211ull;
		}

		bool merged = false;
		std::vector<size_t>& bucket = byHash[hash];
		for (size_t candidate : bucket)
		{
			ParsedTrack& earlier = tracks[candidate];
			if (earlier.notes.Size() != notes.Size() || earlier.repeatedNotes != track.repeatedNotes) continue;

			bool same = true;
			for (size_t n = 0; n < notes.Size() && same; ++n)
			{
				same = earlier.notes.tick[n] == notes.tick[n]
					&& earlier.notes.gate[n] == notes.gate[n]
					&& (earlier.notes.packed[n] & NOTE_DATA_MASK) == (notes.packed[n] & NOTE_DATA_MASK);
			}

			if (!same) continue;

			earlier.multiplicity += track.multiplicity;
			track.notes.Clear();
			track.repeatedNotes = 0;
			merged = true;
			break;
		}

		if (merged)
			continue;

		bucket.push_back(i);
		keptNotes += notes.Size();
	}

	return keptNotes;
}

template <typename Cursor>
auto MultithreadedMIDILoader::ParseTrackDataImpl(Cursor& cursor, size_t chunkIndex, bool collapseRepeats, size_t reserveCount) -> ParsedTrack
{

	thread_local std::array<uint32_t, MIDI_KEYS << 4> stackHead{};
	thread_local std::array<uint32_t, MIDI_KEYS << 4> stackGen{};
	thread_local std::vector<uint32_t> noteNext;
	thread_local uint32_t stackGeneration = 0;

	noteNext.clear();
	if (++stackGeneration == 0)
	{
		stackGen.fill(0);
		stackGeneration = 1;
	}

	auto headOf = [](uint32_t slot)
	{
		return stackGen[slot] == stackGeneration ? stackHead[slot] : UINT32_MAX;
	};

	uint32_t currTick = 0;
	uint8_t prevCommand = 0;
	bool ended = false;

	uint8_t firstChannel = 255;

	ParsedTrack midiTrack;

	midiTrack.notes.Reserve(reserveCount);

	auto addNoteOn = [&](uint8_t channel, uint8_t key, uint8_t vel)
		{
			if (key >= MIDI_KEYS) return;

			const uint32_t slot = ((uint32_t)key << 4) | channel;

			if (vel > 0)
			{
				const uint32_t open = headOf(slot);
				if (collapseRepeats && open != UINT32_MAX
					&& midiTrack.notes.tick[open] == currTick
					&& midiTrack.notes.GetKey(open) == key
					&& midiTrack.notes.GetChannel(open) == channel
					&& midiTrack.notes.GetVelocity(open) == vel)
				{
					midiTrack.repeatedNotes++;
					return;
				}
				const uint32_t id = (uint32_t)midiTrack.notes.Size();
				midiTrack.notes.Emplace(chunkIndex, channel, currTick, key, (uint32_t)(-1), vel);
				noteNext.push_back(open);
				stackGen[slot] = stackGeneration;
				stackHead[slot] = id;
			}
			else
			{
				const uint32_t n = headOf(slot);
				if (n == UINT32_MAX) return;

				stackHead[slot] = noteNext[n];
				const uint32_t gate = currTick - midiTrack.notes.tick[n];
				midiTrack.notes.gate[n] = gate;
			}
		};

	size_t eventCount = 0;
	while (!ended && !cursor.AtEnd())
	{
		if ((++eventCount & 0xFFF) == 0 && !running.load(std::memory_order_relaxed)) break;
		currTick += cursor.VLQ();
		if (cursor.AtEnd()) break;

		uint8_t command = cursor.Byte();
		if (command < 0x80)
		{
			if (prevCommand == 0) continue; // stray data byte with no status to attach it to
			cursor.Retreat();
			command = prevCommand;
		}
		prevCommand = command;

		const uint8_t channel = command & 0x0F;

		if (!midiTrack.multiChannel && (command & 0xF0) >= 0x80 && (command & 0xF0) <= 0xE0)
		{
			if (firstChannel == 255)
			{
				firstChannel = channel;
			}
			else if (firstChannel != channel)
			{
				midiTrack.multiChannel = true;
			}
		}

		switch (command & 0xF0)
		{
		case 0x80:
		{
			if (cursor.Remaining() < 2) { ended = true; break; }
			const uint8_t key = cursor.Byte();
			cursor.Skip(1);

			if (key >= MIDI_KEYS) continue;

			const uint32_t slot = ((uint32_t)key << 4) | channel;
			const uint32_t n = headOf(slot);
			if (n != UINT32_MAX)
			{
				stackHead[slot] = noteNext[n];
				const uint32_t gate = currTick - midiTrack.notes.tick[n];
				midiTrack.notes.gate[n] = gate;
			}

			continue;
		}
		case 0x90:
		{
			if (cursor.Remaining() < 2) { ended = true; break; }
			const uint8_t key = cursor.Byte();
			const uint8_t vel = cursor.Byte();

			addNoteOn(channel, key, vel);

			// Dense black MIDI writes long runs of note-ons at the same tick with running
			// status. Parsing those as one tight loop skips a VLQ and a switch per note.
			if (vel > 0)
			{
				const uint8_t status = (uint8_t)(0x90 | channel);
				while (cursor.Remaining() >= 3 && cursor.Peek(0) == 0x00)
				{
					uint8_t runKey;
					uint8_t runVel;
					size_t advance;

					if (cursor.Peek(1) < 0x80)
					{
						if (cursor.Peek(2) >= 0x80) break;
						runKey = cursor.Peek(1);
						runVel = cursor.Peek(2);
						advance = 3;
					}
					else if (cursor.Peek(1) == status)
					{
						if (cursor.Remaining() < 4 || cursor.Peek(2) >= 0x80 || cursor.Peek(3) >= 0x80) break;
						runKey = cursor.Peek(2);
						runVel = cursor.Peek(3);
						advance = 4;
					}
					else
					{
						break;
					}

					// Velocity zero is a note-off: leave it to the main loop.
					if (runVel == 0) break;

					cursor.Advance(advance);
					if (((++eventCount) & 0xFFF) == 0 && !running.load(std::memory_order_relaxed))
					{
						ended = true;
						break;
					}
					addNoteOn(channel, runKey, runVel);
				}
			}
			continue;
		}
		case 0xA0:
		case 0xB0:
		case 0xE0:
		{
			if (cursor.Remaining() < 2) { ended = true; break; }
			const uint8_t data1 = cursor.Byte();
			const uint8_t data2 = cursor.Byte();

			if (loadOnlyNotes) continue;

			midiTrack.messages.emplace_back(
				currTick,
				((uint32_t)data2 << 16) | ((uint32_t)data1 << 8) | (uint32_t)command
			);
			continue;
		}

		case 0xC0:
		case 0xD0:
		{
			if (cursor.AtEnd()) { ended = true; break; }
			const uint8_t data1 = cursor.Byte();

			if (loadOnlyNotes) continue;

			midiTrack.messages.emplace_back(
				currTick,
				((uint32_t)data1 << 8) | (uint32_t)command
			);
			continue;
		}
		case 0xF0:
		{
			if (command == 0xFF)
			{
				if (cursor.AtEnd()) { ended = true; break; }
				const uint8_t type = cursor.Byte();
				const uint32_t len = cursor.VLQ();

				switch (type)
				{
				case 0x2F:
					ended = true;
					continue;
				case 0x51:
					if (len == 3 && cursor.Remaining() >= 3)
					{
						const long msec = ((long)cursor.Byte() << 16) | ((long)cursor.Byte() << 8) | (long)cursor.Byte();
						// A zero tempo is how damaged files stop time; ignore it instead of
						// dropping the rest of the track.
						if (msec > 0) midiTrack.tempos.emplace_back(currTick, 6.0e7 / (double)msec);
					}
					else
					{
						cursor.Skip(len);
					}
					continue;
				case 0x58:
					if (len == 4 && cursor.Remaining() >= 4)
					{
						const uint8_t numerator = cursor.Byte();
						const uint8_t denominator = (uint8_t)(1 << cursor.Byte());
						cursor.Skip(2);
						midiTrack.timeSignatures.emplace_back(currTick, numerator, denominator);
					}
					else
					{
						cursor.Skip(len);
					}
					continue;
				case 0x59:
					if (len >= 2 && cursor.Remaining() >= 2)
					{
						const int8_t sharpsFlats = (int8_t)cursor.Byte();
						const bool minor = cursor.Byte() != 0;
						cursor.Skip(len - 2);
					}
					else
					{
						cursor.Skip(len);
					}
					continue;
				case 0x03:
				{
					cursor.Skip(len);
					continue;
				}
				case 0x0A:
					cursor.Skip(len);
					continue;
				default:
					cursor.Skip(len);
					continue;
				}
			}

			if (command == 0xF0 || command == 0xF7)
			{
				const uint32_t len = cursor.VLQ();
				cursor.Skip(len);
				continue;
			}

			if (command == 0xF2)
			{
				cursor.Skip(2);
				continue;
			}

			if (command == 0xF3)
			{
				cursor.Skip(1);
				continue;
			}

			continue;
		}
		default:
			continue;
		}
	}

	midiTrack.length = currTick;
	return midiTrack;
}

AbstractMIDILoader::ParsedTrack MultithreadedMIDILoader::ParseTrackData(RawTrackChunk& chunk, bool collapseRepeats)
{
	ByteCursor cursor{ chunk.data, chunk.data + chunk.length };
	const size_t reserveCount = std::min<size_t>(chunk.length / 8 + 16, size_t(1) << 20);
	return ParseTrackDataImpl(cursor, chunk.index, collapseRepeats, reserveCount);
}

uint32_t MultithreadedMIDILoader::ReadVLQ(const uint8_t*& bytesPtr)
{
	uint32_t vlq = 0;
	while (true)
	{
		uint8_t b = *bytesPtr++;
		vlq = (vlq << 7) | ((uint32_t)(b & 0x7F));
		if (!(b & 0x80)) break;
	}
	return vlq;
}