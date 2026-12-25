#pragma once

#include <string>
#include <vector>

// The Help window's "What's new" page (also opened by Help > What's New) shows this list.
// Newest version first; each bullet is something the version added, removed or changed, taken
// from the commits it was released from.
struct CometVersionEntry
{
	const char* version;
	const char* date;
	std::vector<const char*> changes;
};

inline const std::vector<CometVersionEntry>& GetCometVersionHistory()
{
	static const std::vector<CometVersionEntry> history = {
		{ "2.0.7", "2026-12-25", {
			"Add 31 EDO tuning in the MIDI tab: MIDI note numbers count 31-EDO steps, as in PFAviz++, and notes stay on their real keys for display.",
			"Add Show Splash MIDI in the MIDI tab: Comet loads the built-in splash MIDI (Splash MIDI.mid) at start, on by default.",
			"Accept .mid31 files in the Open dialog.",
		} },
		{ "2.0.6", "2026-12-24", {
			"Add the Help window with searchable topics, the About page and the version history; Help > What's New opens it.",
			"Add File > Open recent with the last 10 MIDI files, saved in config.yml.",
			"Fill in the missing translations in every language and translate the new menu and Help window text.",
			"Add a GitHub Actions build check on every push and pull request.",
		} },
		{ "2.0.5", "2026-12-17", {
			"Keep the note counter on the original MIDI note count after dedupe, while playback and audio stay deduplicated.",
			"Fix Synthesia dark notes disappearing when the app restarts.",
			"Save and load whole-number settings correctly.",
		} },
		{ "2.0.4", "2026-12-16", {
			"Collapse repeated note-ons while parsing huge tracks, so a proven repeat stores one small note set instead of billions of notes and no longer sends them to the synth.",
			"Stream the proven repeat track instead of buffering the whole 4 GB cycle in memory.",
			"Restore note dedupe after the merge, so identical notes are kept once.",
			"Save Fast DeDupe, playback speed, counter field visibility, resource pack, prerendered volume and all renderer and audio settings in config.yml.",
			"Apply saved playback speed, counter field visibility and resource pack at startup.",
		} },
		{ "2.0.2", "2026-12-12", {
			"Check every byte of a repeated archive layer before Fast DeDupe fills it, so its notes and note-block index match a normal load.",
			"Reach the real note total in the counter, the Mod tab and the load report when a proven repeat stores only one cycle.",
			"Build the note counter from the song's real length instead of its tick count, so it no longer reserves empty space at the end.",
			"Download the release zip first, install its missing DLLs, and then install the release or debug exe as Comet.exe.",
			"Publish both build types and a complete win64 zip from one release tag.",
		} },
		{ "2.0.1", "2026-12-11", {
			"Fix the release workflow so a tag publishes both exes and a complete zip.",
			"Add realtime synthesizer selection and remove /showIncludes.",
			"Fix range-for variable redefinitions that break the VS 2022 build.",
		} },
		{ "2.0.0", "2026-12-10", {
			"Keep special-character MIDI filenames through archives, launch options and rendered videos.",
			"Save settings on any close, not only on Apply & Close.",
			"Bring Comet forward again when a dialog closes; it no longer hides behind other windows.",
			"Add hot reload, batch rendering, the load report, drag-and-drop and a real Cancel.",
			"Add the release/debug update selector.",
			"Add the MOD note multiplier, the Graph overlay, the per-track split and the .CJCMCG counter source.",
			"Keep a huge multiplied note count on one line instead of wrapping it.",
			"Keep the note counter panel's width fixed while its numbers grow.",
			"Keep the Graph on one round y-scale and show its size sliders as real percentages.",
			"Load very large MIDIs with the realtime audio engine without running out of memory, and show a failed load instead of closing.",
			"Load layered archives whose repeated tracks hold billions of notes, by counting the repeats instead of copying them.",
			"Give every note track its own multiplier weight, and fold tracks that differ only in name when the notes cannot all be stored.",
			"Reach the song's real note total in the counter, the Mod tab and the load report even when repeats were only counted.",
			"Show how far the counter has got towards the target, and warn when a .CJCMCG chart does not match the song.",
			"Refuse an archive whose MIDI cannot be decompressed in memory before decoding it, and report decompress and merge times.",
			"Refresh the counter font list when a font is added to assets/fonts.",
			"Use a dark native title bar on every Comet window when Comet dark is selected.",
			"Move the counter source to the MIDI tab and the Graph settings to the Counter & Stats page.",
			"Add Help > What's New and hide the user's folder name in the load report.",
		} },
		{ "v1.11.22b", "2026-12-05", {
			"Install only prebuilt updater builds and publish releases from a tag.",
			"Fix updates for releases published as pre-releases.",
		} },
		{ "v1.11.21b", "2026-11-27", {
			"Add the banner reveal and artwork customization.",
		} },
		{ "v1.11.20b", "2026-11-27", {
			"Add sheet-music sizing.",
			"Retire unused beta features.",
		} },
		{ "v1.11.19b", "2026-11-26", {
			"Rebuild the score view.",
			"Use Wikimedia Commons SVG glyphs in the score view.",
		} },
		{ "v1.11.18b", "2026-11-26", {
			"Add Synthesia sheet music and a full intro lead-in.",
			"Add the 256-key display range.",
			"Remove the theme editor.",
		} },
		{ "v1.11.17b", "2026-11-25", {
			"Port the 1.10.0b beta's localization and playback speed.",
			"Make Synthesia REMASTERED a built-in visual theme.",
			"Use Synthesia's play bar in the Synthesia theme.",
			"Clamp theme indices when loading and reloading themes.",
			"Remove the experimental visual-themes feature.",
		} },
		{ "v1.11.16b", "2026-11-23", {
			"Match the Synthesia title banner to the light and dark themes.",
		} },
		{ "v1.11.15b", "2026-11-23", {
			"Restore the packed-MIDI fast path for large files.",
		} },
		{ "v1.11.14b", "2026-11-22", {
			"Fix overlay font matching.",
			"Add a Synthesia banner scale.",
		} },
		{ "v1.11.13b", "2026-11-22", {
			"Parse streamed tracks in parallel and stress-test repeated tracks.",
		} },
		{ "v1.11.12b", "2026-11-22", {
			"Support split RAR volumes with genuine RAR5 and RAR4 files.",
		} },
		{ "v1.11.11b", "2026-11-21", {
			"Stream MIDI entries out of 7z, zip and RAR archives.",
			"Show split archive parts in the open dialog.",
			"Bound streamed note memory and open split archives.",
		} },
		{ "v1.11.10b", "2026-11-21", {
			"Skip notes that already ended when tracking polyphony.",
			"Find packed note tails by index instead of rescanning from tick 0.",
			"Render every PFA note instead of culling sub-pixel ones.",
			"Add async per-key preparation and large-file reliability improvements.",
		} },
		{ "v1.11.9b", "2026-11-16", {
			"Harden crash reporting and prepare a portable release.",
		} },
		{ "v1.11.8b", "2026-11-15", {
			"Map legacy note tracks to their stored track for aura weights.",
			"Keep aura size tied to its setting and scale it with stacked notes.",
			"Cover the legacy note-track mapping with repeated tracks.",
		} },
		{ "v1.11.7b", "2026-11-15", {
			"Load large MIDIs through packed tracks instead of per-key render stores.",
		} },
		{ "v1.11.6b", "2026-11-15", {
			"Restore held-note auras and trim large-file load work.",
		} },
		{ "v1.11.5b", "2026-11-15", {
			"Load large black MIDIs faster and count every note.",
		} },
		{ "v1.11.4b", "2026-11-14", {
			"Stream nested xz archives and dedupe repeated notes.",
			"Prove repeated archive cycles instead of decoding all of them.",
		} },
		{ "v1.11.3b", "2026-11-14", {
			"Guard per-note KDMAPI sends and stop unloading the DLL under them.",
			"Show a driver fault in the app instead of leaving it in the console.",
		} },
		{ "v1.11.2b", "2026-11-14", {
			"Catch faults from the OmniMIDI driver instead of crashing after a load.",
		} },
		{ "v1.11.1b", "2026-11-13", {
			"Merge notes inside tick windows instead of one heap over every track.",
			"Distribute single-track files directly and sort 4-byte indices instead of notes.",
			"Reuse open-note stacks per thread and stop over-threading tiny tracks.",
			"Only treat tracks as repeats when their bytes match, and parse in blocks.",
		} },
		{ "v1.11.0b", "2026-11-13", {
			"Port the upstream November changes.",
			"Remove the GPU engines and target OmniMIDI v2.",
			"Let the graphics-card setting pick one card from this PC.",
			"Describe the audio buffer as rendering 30 seconds ahead.",
			"Load MIDI with the mapped parser on every file.",
		} },
		{ "v1.10.0b", "2026-11-08", {
			"Render only the first chunk ahead, and let the updater fetch or build either configuration.",
			"Add GPU MIDI outs and stream the render ahead of the playhead.",
			"Build updates from source and add the Mod tab.",
			"Import the Comet Systematics MOD source tree.",
		} },
		{ "1.9.0b", "2026-08-28", {
			"Fix navigation-bar appearance.",
			"Finish the update checker and add a message dialog.",
			"Fix enhanced-renderer aspect ratio issues.",
			"Add more Synthesia styles and a render range.",
			"Add tick seeking with the < and > keys.",
			"Separate FPS and Buffer from the note counter.",
		} },
		{ "1.7.0b", "2026-08-04", {
			"Add the MIDI name to the window title.",
			"Make the settings window resizable.",
			"Add HSV shift and brightness options to the enhanced renderer's keyboard.",
			"Replace glBufferSubData with glMapBufferRange for note rendering.",
			"Switch the note array from AoS to SoA and dedupe rendering.",
			"Fix the PPQ value in ticks when loading a MIDI.",
			"Let the note counter widen instead of squeezing a label that is too wide.",
		} },
		{ "1.6.2b", "2026-07-11", {
			"Remove the external shaders.",
		} },
		{ "1.5.0b", "2026-07-07", {
			"Update the licence.",
		} },
		{ "1.4.0b", "2026-06-22", {
			"No functional changes were recorded for this build.",
		} },
		{ "1.3.0b", "2026-06-22", {
			"Version bump only.",
		} },
		{ "1.0.0b", "2026-06-06", {
			"First beta release.",
			"Add note-counter rendering and actual video rendering.",
			"Add note rendering and initial playback.",
		} },
	};

	return history;
}
