#include "ColorPaletteList.h"
#include "Render/GPUImage.h"
#include <filesystem>
#include "Utils.h"

#include "stb_image.h"
#include "stb_image_write.h"

namespace
{
	// SYSTEMATICS MOD: the default palettes hold shades of the theme's red instead of a
	// full rainbow, so notes and the keys they press stay red. Tracks still get distinct
	// shades because each slot sits at a different saturation/brightness.
	constexpr int PALETTE_SLOTS_8 = 8;
	constexpr int PALETTE_SLOTS_16 = 16;

	const char* const DEFAULT_PALETTE_8 = "./colors/Systematics8.png";
	const char* const DEFAULT_PALETTE_16 = "./colors/Systematics16.png";

	void FillPalette(unsigned char* colorData, int slots, bool legacyRainbow)
	{
		for (int track = 0; track < slots; track++)
		{
			for (int channel = 0; channel < 16; channel++)
			{
				const int colorIdx = (channel + track) % slots;
				const float t = (float)colorIdx / (float)slots;

				float r = 0.f, g = 0.f, b = 0.f;
				if (legacyRainbow)
				{
					ImGui::ColorConvertHSVtoRGB(t, 1.0f, 1.0f, r, g, b);
				}
				else
				{
					ImGui::ColorConvertHSVtoRGB(t * 0.01f, 0.95f - t * 0.25f, 0.65f + t * 0.35f, r, g, b);
				}

				const int imageIdx = ((track << 4) + channel) * 3;
				colorData[imageIdx + 0] = (unsigned char)(r * 255.f);
				colorData[imageIdx + 1] = (unsigned char)(g * 255.f);
				colorData[imageIdx + 2] = (unsigned char)(b * 255.f);
			}
		}
	}

	// True when the palette image is exactly the rainbow default older builds wrote, so the
	// upgrade can replace it without touching palettes the user edited.
	bool IsLegacyRainbowPalette(const std::filesystem::path& path, int slots)
	{
		int w = 0, h = 0, c = 0;
		unsigned char* data = stbi_load(path.string().c_str(), &w, &h, &c, 3);
		if (!data) return false;

		bool matches = (w == 16 && h == slots);
		if (matches)
		{
			std::vector<unsigned char> expected((size_t)16 * slots * 3);
			FillPalette(expected.data(), slots, true);

			for (size_t i = 0; i < expected.size() && matches; i++)
				matches = data[i] == expected[i];
		}

		stbi_image_free(data);
		return matches;
	}
}

ColorPaletteList::ColorPaletteList()
{
	ReloadList();
}

void ColorPaletteList::ReloadList()
{
	ValidateColorPaletteList();
	palettes.clear();
	for (const auto& palette : std::filesystem::directory_iterator("./colors"))
	{
		if (!palette.is_regular_file()) continue;
		if (palette.path().extension().string() != ".png") continue;

		auto p = LoadPaletteFromImage(palette.path().string());
		palettes.push_back(p);
	}
	if (currentPalette >= palettes.size()) currentPalette = palettes.size() - 1;
}

void ColorPaletteList::ValidateColorPaletteList()
{
	if (!Utils::FolderExists("./colors"))
	{
		CreateDefaultColorPalettes();
		return;
	}

	// SYSTEMATICS MOD: swap an untouched rainbow default from an older build for the red
	// default. Palettes the user edited or added are left alone.
	bool removedLegacy = false;
	const std::pair<const char*, int> legacyPalettes[] = {
		{ "./colors/Rainbow8.png", PALETTE_SLOTS_8 },
		{ "./colors/Rainbow16.png", PALETTE_SLOTS_16 },
	};

	for (const auto& legacy : legacyPalettes)
	{
		const std::filesystem::path path(legacy.first);
		if (!std::filesystem::exists(path)) continue;
		if (!IsLegacyRainbowPalette(path, legacy.second)) continue;

		std::error_code ec;
		std::filesystem::remove(path, ec);
		if (!ec) removedLegacy = true;
	}

	size_t numColors = 0;
	for (const auto& palette : std::filesystem::directory_iterator("./colors"))
	{
		if (!palette.is_regular_file()) continue;
		if (palette.path().extension().string() != ".png") continue;
		numColors++;
	}
	if (numColors == 0 || removedLegacy) CreateDefaultColorPalettes(false);
}

void ColorPaletteList::CreateDefaultColorPalettes(bool makeFolder)
{
	if (makeFolder) std::filesystem::create_directory("./colors");

	// default palette (8 slots), written first so palette 0 keeps the same slots
	{
		std::array<unsigned char, 16 * 8 * 3> colorData{};
		FillPalette(colorData.data(), PALETTE_SLOTS_8, false);
		stbi_write_png(DEFAULT_PALETTE_8, 16, 8, 3, colorData.data(), 16 * 3);
	}

	// 16-slot palette
	{
		std::array<unsigned char, 16 * 16 * 3> colorData{};
		FillPalette(colorData.data(), PALETTE_SLOTS_16, false);
		stbi_write_png(DEFAULT_PALETTE_16, 16, 16, 3, colorData.data(), 16 * 3);
	}
}

ColorPaletteEntry ColorPaletteList::LoadPaletteFromImage(const std::filesystem::path& path)
{
	ColorPaletteEntry palette;
	palette.name = path.filename().string();

	int w, h, c;
	unsigned char* data = stbi_load(path.string().c_str(), &w, &h, &c, 3);

	if (!data) return palette;

	for (int y = 0; y < h; y++)
	{
		for (int x = 0; x < w; x++)
		{
			int imageIndex = (y * w + x) * 3;
			std::array<float, 3> color{};
			color[0] = (float)(data[imageIndex + 0]) / 255.0f;
			color[1] = (float)(data[imageIndex + 1]) / 255.0f;
			color[2] = (float)(data[imageIndex + 2]) / 255.0f;
			palette.palette.push_back(color);
		}
	}

	stbi_image_free(data);

	return palette;
}
