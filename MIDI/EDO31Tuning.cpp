#include "EDO31Tuning.h"

#include <algorithm>
#include <cstdint>

namespace
{
	// PFAviz++ Tuning31: for each 31-EDO step in the octave, the 12-key piano key offset and
	// the lane (0-2) whose tuned channel plays it.
	constexpr uint8_t kSteps[31][2] = {
		{ 0, 0 }, { 0, 1 }, { 1, 0 }, { 1, 1 }, { 2, 2 }, { 2, 0 }, { 2, 1 }, { 3, 0 },
		{ 3, 1 }, { 4, 2 }, { 4, 0 }, { 4, 1 }, { 5, 2 }, { 5, 0 }, { 5, 1 }, { 6, 0 },
		{ 6, 1 }, { 7, 2 }, { 7, 0 }, { 7, 1 }, { 8, 0 }, { 8, 1 }, { 9, 2 }, { 9, 0 },
		{ 9, 1 }, { 10, 0 }, { 10, 1 }, { 11, 2 }, { 11, 0 }, { 11, 1 }, { 12, 2 },
	};
}

const uint8_t EDO31Tuning::ScaleMessages[3][kScaleMessageSize] = {
	{ 0xF0, 0x7F, 0x7F, 0x08, 0x09, 0x00, 0x48, 0x49, 0x40, 0x00, 0x31, 0x46, 0x3B, 0x6F, 0x2D, 0x35, 0x37, 0x5E, 0x42, 0x08, 0x33, 0x4E, 0x3D, 0x77, 0x2F, 0x3D, 0x39, 0x67, 0x2B, 0x2D, 0x35, 0x56, 0xF7 },
	{ 0xF0, 0x7F, 0x7F, 0x08, 0x09, 0x01, 0x11, 0x12, 0x58, 0x63, 0x4A, 0x29, 0x54, 0x52, 0x46, 0x18, 0x50, 0x42, 0x5A, 0x6B, 0x4C, 0x31, 0x56, 0x5A, 0x48, 0x21, 0x52, 0x4A, 0x44, 0x10, 0x4E, 0x39, 0xF7 },
	{ 0xF0, 0x7F, 0x7F, 0x08, 0x09, 0x02, 0x22, 0x24, 0x27, 0x1C, 0x18, 0x63, 0x23, 0x0C, 0x14, 0x52, 0x1E, 0x7B, 0x29, 0x25, 0x1A, 0x6B, 0x25, 0x14, 0x16, 0x5A, 0x21, 0x04, 0x12, 0x4A, 0x1C, 0x73, 0xF7 },
};

uint8_t EDO31Tuning::GroupBase(uint8_t channel)
{
	if (channel < 9) return (uint8_t)(channel - channel % 3);
	if (channel == 9) return 9;
	return (uint8_t)(channel - (channel - 10) % 3);
}

void EDO31Tuning::Pitch(uint8_t note, uint8_t channel, uint8_t& outChannel, uint8_t& outKey)
{
	if (channel == 9)
	{
		outChannel = channel;
		outKey = note;
		return;
	}

	const uint8_t base = GroupBase(channel);
	const uint8_t lane = kSteps[note % 31][1];
	const unsigned key = kSteps[note % 31][0] + 12u * (note / 31) + 24u * (channel - base);
	outChannel = (uint8_t)(base + lane);
	outKey = (uint8_t)key; // may be 128 or more: callers drop such notes
}

int EDO31Tuning::MapMessage(uint32_t message, uint32_t out[3])
{
	const uint8_t status = (uint8_t)(message & 0xFF);
	const uint8_t type = status & 0xF0;
	const uint8_t channel = status & 0x0F;

	if (type == 0x80 || type == 0x90 || type == 0xA0)
	{
		const uint8_t note = (uint8_t)((message >> 8) & 0xFF);
		uint8_t outChannel = 0, outKey = 0;
		Pitch(note, channel, outChannel, outKey);
		if (outKey >= 128) return 0;
		out[0] = (message & ~0xFF0Fu) | outChannel | ((uint32_t)outKey << 8);
		return 1;
	}

	if (channel != 9 && type >= 0xB0 && type <= 0xE0)
	{
		const uint8_t base = GroupBase(channel);
		for (uint8_t lane = 0; lane < 3; ++lane)
			out[lane] = (message & ~0x0Fu) | (uint32_t)(base + lane);
		return 3;
	}

	out[0] = message;
	return 1;
}

void EDO31Tuning::NeutralMessages(uint8_t out[3][kScaleMessageSize])
{
	for (int lane = 0; lane < 3; ++lane)
	{
		std::copy(ScaleMessages[lane], ScaleMessages[lane] + kScaleMessageSize, out[lane]);
		for (int i = 8; i < 32; i += 2)
		{
			out[lane][i] = 0x40;
			out[lane][i + 1] = 0x00;
		}
	}
}
