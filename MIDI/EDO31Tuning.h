#pragma once

#include <cstdint>

// 31-EDO tuning, following PFAviz++ (Tuning31).
//
// MIDI note numbers are 31-EDO steps: 31 steps make an octave. A step is played on one of
// three lanes (the three channels of a channel group) and folded onto a 12-key piano key;
// the lanes are retuned to 31-EDO by MIDI Tuning Standard Scale/Octave Tuning messages.
// Channel 9 (drums) is left alone.
//
// The sequence keeps its notes and events as written, so the renderers show the 31-EDO steps
// at their own keys (0-255). The audio engines map each message as they send it, the way
// PFAviz++'s ScaleTunedOutput does.
namespace EDO31Tuning
{
	// First channel of the note's 3-channel group (0-2, 3-5, 6-8, 10-12, 13-15; 9 is drums).
	uint8_t GroupBase(uint8_t channel);

	// Maps a 31-EDO step (MIDI note number) on an input channel to the output channel and
	// piano key that play it. The key can be 128 or more; such notes are not played.
	void Pitch(uint8_t note, uint8_t channel, uint8_t& outChannel, uint8_t& outKey);

	// Maps one MIDI channel message for the 31-EDO output, as PFAviz++'s ScaleTunedOutput
	// does:
	//  - 0x80/0x90/0xA0 (note off/on, polyphonic pressure): the step moves to the lane
	//    channel and piano key from Pitch(); dropped when the key is 128 or more.
	//  - 0xB0-0xE0 on non-drum channels: copied to all three channels of the group.
	//  - everything else (drums, system messages): unchanged.
	// Writes up to 3 messages to out and returns how many; 0 means the message is not sent.
	int MapMessage(uint32_t message, uint32_t out[3]);

	// MIDI Tuning Standard Scale/Octave Tuning (2-byte form, real-time) for the three lanes:
	// F0 7F 7F 08 09 <channel mask> <12 x 14-bit tuning> F7.
	// The bytes are PFAviz++'s, so a synth tunes the lanes to the same 31-EDO pitches.
	inline constexpr int kScaleMessageSize = 33;
	extern const uint8_t ScaleMessages[3][kScaleMessageSize];

	// Equal-temperament (neutral) tuning messages, for putting a synth back after 31-EDO.
	void NeutralMessages(uint8_t out[3][kScaleMessageSize]);
}
