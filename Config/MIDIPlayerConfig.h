#pragma once

#include "imgui.h"

#include "ConfigSection.h"
#include "../MIDI/MIDIDefs.h"
#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

enum class RendererType
{
	PFA,
	Synthesia,
	Textured,
	Enhanced,
	MIDITrail,
	Channels,
	Velocities,
	CounterOnly
};

enum class NoteCounterStyle
{
	UMP,
	MIDITrail
};

enum class NoteCounterAlignment
{
	TopLeft,
	TopCenter, // only available for MIDITrail-style counter
	TopRight
};

static const NoteCounterStyle DEFAULT_NOTE_COUNTER_STYLE = NoteCounterStyle::UMP;
static const NoteCounterAlignment DEFAULT_NOTE_COUNTER_ALIGNMENT = NoteCounterAlignment::TopRight;
static const int DEFAULT_NOTE_COUNTER_WIDTH = 200;

inline const std::string ToString(RendererType type)
{
	switch (type)
	{
		case RendererType::PFA:         return "Piano From Above";
		case RendererType::Synthesia:   return "Synthesia";
		case RendererType::Textured:    return "Textured";
		case RendererType::Enhanced:    return "Enhanced Graphics";
		case RendererType::MIDITrail:   return "MIDITrail";
		case RendererType::Channels:    return "Channels";
		case RendererType::Velocities:  return "Velocities";
		case RendererType::CounterOnly: return "Counter Only";
	}

	return "Unknown";
}

struct MIDIPlayerConfig
{
	struct ConfigApp
	{
		static constexpr size_t MAX_RECENT_FILES = 10;

		size_t currThemeID = 0;
		std::string language = "en-US";
		// Last MIDI files that finished loading, newest first. Shown in File > Open recent.
		std::vector<std::string> recentFiles;
	};

	struct ConfigOverlayInfo
	{
		static constexpr float MIN_SCALE = 0.25f;
		static constexpr float MAX_SCALE = 8.0f;

		float scale = 1.0f;
		std::string selectedFontPath = "";
		bool showDuration = false;
		bool showTick = true;
		bool showTime = true;
		bool showBpm = true;
		bool showNotes = true;
		bool showNps = true;
		bool showPolyphony = true;
		bool blurBehind = true;

		ImVec4 backgroundCol = ImVec4(0.f, 0.f, 0.f, 0.6f);
		ImVec4 textCol = ImVec4(1.f, 1.f, 1.f, 1.f);

		NoteCounterStyle overlayStyle = DEFAULT_NOTE_COUNTER_STYLE;
		NoteCounterAlignment overlayAlignment = DEFAULT_NOTE_COUNTER_ALIGNMENT;
	};

	struct ConfigOverlay
	{
		bool opaque;
	};

	// The Graph overlay: a scrolling line graph of the counter's NPS and polyphony, drawn on the
	// left by default. Each series has its own colour and the axis labels use the same font as the
	// note counter (overlayInfo.selectedFontPath).
	struct ConfigGraph
	{
		bool enabled = false;

		// Series colours. NPS is red, polyphony cyan, matching the reference look.
		ImVec4 npsColor = ImVec4(1.0f, 0.0f, 0.0f, 1.0f);
		ImVec4 polyColor = ImVec4(0.0f, 1.0f, 1.0f, 1.0f);

		// Draw NPS and polyphony as two stacked graphs (NPS on top, polyphony below), each with its
		// own y-axis, instead of overlaying both lines on one shared axis.
		bool separate = false;

		// Seconds of history kept on screen at once.
		float windowSeconds = 10.0f;
		// Panel size as a fraction of the viewport.
		float widthFraction = 0.32f;
		float heightFraction = 0.40f;

		// How long the y-axis spends zooming back out when a peak scrolls off the left edge. The
		// actual duration slides between these two bounds with the height of the graph: a low graph
		// retracts near the minimum, a tall one near the maximum.
		float zoomOutMinSeconds = 1.0f;
		float zoomOutMaxSeconds = 3.0f;

		NoteCounterAlignment alignment = NoteCounterAlignment::TopLeft;
	};

	struct ConfigMIDI
	{
		bool multithreadedLoading = true;
		bool timeBasedLoading = false;
		bool loadNotesOnly = false;
		bool usePlayThread = true;
		bool fastDedupe = false;
		// Play the file as 31-EDO (MIDI note numbers are 31-EDO steps); see MIDI/EDO31Tuning.h.
		bool edo31Tuning = false;
		// Load the built-in splash MIDI when Comet starts.
		bool showSplashMidi = true;
		float playSpeed = 1.0f;
		// Path to an optional .CJCMCG chart used as the note counter/graph source. Empty means the
		// counter simply counts the loaded MIDI.
		std::string cjcmcgPath = "";
		// A chart made for another cut of the song has its own timeline. When this is on, the chart
		// is mapped onto the song's length so the counter keeps up with the video.
		bool cjcmcgStretch = false;
	};

	struct ConfigNavigation
	{
		bool alwaysHideBar = false;
		float seekForwardSeconds = 10.0f;
		float seekBackwardSeconds = 10.0f;
	};

	// One track's share of the multiplier. `weight` multiplies the global value for that track:
	// 0 leaves the track at 1x (a melody), 1 is the normal factor, 2..1000 farms it harder.
	struct TrackWeight
	{
		uint16_t track = 0;
		uint16_t weight = 1;

		// Lets the renderers tell whether the weights they sampled under are still current (C++20
		// does not generate this for an aggregate).
		bool operator==(const TrackWeight&) const = default;
	};

	// Display-only "note farming" multiplier. It never touches the real note data, the
	// renderer or the audio; it only inflates the counts shown by the note counter overlay.
	//   displayed = (weighted notes - melody) x multiplier + melody + plain notes
	// where a track's weighted notes are its notes times its weight, and `plain` is the notes of
	// the tracks pinned to weight 0.
	struct ConfigMultiplier
	{
		static constexpr uint16_t MAX_TRACK_WEIGHT = 1000;

		bool enabled = false;
		// Decimal digits kept as a string so absurdly large values (googol, centillion...)
		// survive round-tripping through config.yml. "1" means disabled.
		std::string value = "1";
		// Leading notes that are left untouched (the melody).
		uint64_t melodyNotes = 0;
		// NPS/polyphony are only boosted once they climb above this value.
		// 0 boosts unconditionally, whatever the note count.
		uint64_t npsPolyBoostThreshold = 0;
		// Per-track weights (0-based note-track index, i.e. the track numbers the note data itself
		// carries). Only tracks that differ from the normal 1 are stored, so a 62,831-track file
		// still produces a short config.
		std::vector<TrackWeight> trackWeights{};
		// Preset clicks hand back a random number of the preset's size instead of a round power of
		// ten, so the counter reads like a real note count.
		bool randomizePresets = false;
		// Whether the Graph overlay's NPS/polyphony lines are inflated by the multiplier too, so the
		// graph matches the counter. Off leaves the graph showing the real rates.
		bool multiplyGraph = true;

		bool IsActive() const { return enabled && value != "1"; }

		// `trackWeights` is kept sorted by track, so a file with thousands of overrides still looks
		// one up in a few comparisons.
		uint16_t WeightFor(uint16_t track) const
		{
			const auto it = std::lower_bound(trackWeights.begin(), trackWeights.end(), track,
				[](const TrackWeight& entry, uint16_t value) { return entry.track < value; });

			return it != trackWeights.end() && it->track == track ? it->weight : 1;
		}

		bool HasTrackWeights() const
		{
			return std::any_of(trackWeights.begin(), trackWeights.end(),
				[](const TrackWeight& entry) { return entry.weight != 1; });
		}

		// True when some track is pinned to 1x, which is what the counter has to report separately.
		bool HasPlainTracks() const
		{
			return std::any_of(trackWeights.begin(), trackWeights.end(),
				[](const TrackWeight& entry) { return entry.weight == 0; });
		}

		bool IsTrackMultiplied(uint16_t track) const { return WeightFor(track) != 0; }

		void SetTrackWeight(uint16_t track, uint16_t weight)
		{
			if (weight > MAX_TRACK_WEIGHT) weight = MAX_TRACK_WEIGHT;

			const auto it = std::find_if(trackWeights.begin(), trackWeights.end(),
				[track](const TrackWeight& entry) { return entry.track == track; });

			if (weight == 1)
			{
				if (it != trackWeights.end()) trackWeights.erase(it);
				return;
			}

			if (it != trackWeights.end())
			{
				it->weight = weight;
				return;
			}

			trackWeights.push_back({ track, weight });
			std::sort(trackWeights.begin(), trackWeights.end(),
				[](const TrackWeight& a, const TrackWeight& b) { return a.track < b.track; });
		}

		void SetTrackMultiplied(uint16_t track, bool multiplied)
		{
			SetTrackWeight(track, multiplied ? 1 : 0);
		}
	};

	// Crash reporting. The destination is compiled into the app (CrashReporter::DISCORD_WEBHOOK_URL),
	// so there is no URL here for a user or a config file to change; only the on/off switch lives in
	// config. Nothing is captured or sent until the user opts in.
	struct ConfigCrashReports
	{
		// Off by default: nothing is captured or sent until the user opts in.
		bool enabled = false;
	};

	struct ConfigRender
	{
		int GetWidth() { return width; }
		void SetWidth(int width)
		{
			this->width = width;
			if (this->width > 16384)
				this->width = 16384;
			else if (this->width < 128)
				this->width = 128;
		}
		int GetHeight() { return height; }
		void SetHeight(int height)
		{
			this->height = height;
			if (this->height > 16384)
				this->height = 16384;
			else if (this->height < 200)
				this->height = 200;
		}
		int GetFPSLimit()
		{
			return fpsLimit;
		}
		void SetFPSLimit(int fpsLimit)
		{
			this->fpsLimit = fpsLimit;
			if (this->fpsLimit > 240)
				this->fpsLimit = 240;
			else if (this->fpsLimit < 15 && this->fpsLimit > 0)
				this->fpsLimit = 15;
			else if (this->fpsLimit <= 0)
				this->fpsLimit = 0; // uncapped fps xd
		}
		bool GetVSync()
		{
			return vsync;
		}
		void SetVSync(bool vsync)
		{
			this->vsync = vsync;
		}
		ImVec4 GetBackground()
		{
			return background;
		}
		void SetBackground(float r, float g, float b)
		{
			background.x = r;
			background.y = g;
			background.z = b;
		}

		ImVec4 GetBarColor()
		{
			return barColor;
		}
		void SetBarColor(float r, float g, float b)
		{
			barColor.x = r;
			barColor.y = g;
			barColor.z = b;
		}

		bool GetUseColorsFromImage() { return useColorsFromImage; }
		void SetUseColorsFromImage(bool useColors) { useColorsFromImage = useColors; }

		RendererType GetCurrentRenderer() { return currentRenderer; }
		void SetCurrentRenderer(RendererType renderer)
		{
			currentRenderer = renderer;
		}

		int GetKeyFirst() { return keyFirst; }
		void SetKeyFirst(int key)
		{
			if (key < 0) key = 0;
			if (key > keyLast) key = keyLast;
			
			if (keyFirst != key)
			{
				keyFirst = key;
				keyRangeChanged = true;
			}
		}

		int GetKeyLast() { return keyLast; }
		void SetKeyLast(int key)
		{
			if (key > MIDI_KEYS - 1) key = MIDI_KEYS - 1;
			if (key < keyFirst) key = keyFirst;
			
			if (keyLast != key)
			{
				keyLast = key;
				keyRangeChanged = true;
			}
		}

		bool ConsumeKeyRangeChanged()
		{
			bool tmp = keyRangeChanged;
			keyRangeChanged = false;
			return tmp;
		}

		bool showCounter = true;
		bool showStats = true;
		bool loopColors = true;
		bool shuffleColors = false;
		int shuffleSeed = 0;
		int paletteID = 0;

		const std::string& GetResourcePack() const { return resourcePack; }
		void SetResourcePack(const std::string& pack) { resourcePack = pack; }
	private:
		int width = 1280;
		int height = 720;
		int fpsLimit = 120;
		bool vsync = true;
		double renderInterval = 5.0;
		ImVec4 background = ImVec4(0.0, 0.0, 0.0, 1.0);
		ImVec4 barColor = ImVec4(0.52, 0.0, 0.0, 1.0);
		RendererType currentRenderer = RendererType::PFA;
		
		bool usePFAColors = false;
		bool useColorsFromImage = false;
		
		int keyFirst = 0;
		int keyLast = 127;
		bool keyRangeChanged = false;

		std::string resourcePack = "";
		std::string font = "Monospaced";
		MIDIPlayerConfig::ConfigOverlay overlay{};
	};

	int version = 0;
	std::string language = "en";

	ConfigApp app{};
	ConfigMIDI midi{};
	ConfigNavigation navigation{};
	ConfigRender render{};
	ConfigOverlayInfo overlayInfo{};
	ConfigGraph graph{};
	ConfigMultiplier multiplier{};
	ConfigCrashReports crashReports{};

	YAML::Node audioSettings;
	YAML::Node renderersSettings;

	void LoadConfigOrDefault();
	void SaveConfig();
};