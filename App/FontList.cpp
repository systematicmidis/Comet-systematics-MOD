#include "FontList.h"
#include "Utils.h"
#include "imgui.h"
#include "Fonts.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <iostream>

namespace
{
	std::string ToLower(std::string text)
	{
		for (char& c : text)
			c = (char)std::tolower((unsigned char)c);
		return text;
	}
}

FontList::FontList()
{
	ReloadList();
}

std::vector<std::string> FontList::ScanFontPaths()
{
	std::vector<std::string> paths;

	if (!std::filesystem::exists(FONT_FOLDER)) return paths;

	std::error_code ec;
	for (const auto& entry : std::filesystem::directory_iterator(FONT_FOLDER, ec))
	{
		std::error_code fileEc;
		if (!entry.is_regular_file(fileEc) || fileEc) continue;

		// skip localization fonts
		if (entry.path().stem().string().starts_with("i18n.")) continue;

		const std::string ext = ToLower(entry.path().extension().string());
		if (ext != ".ttf" && ext != ".otf") continue;

		paths.push_back(entry.path().string());
	}

	std::sort(paths.begin(), paths.end());
	return paths;
}

void FontList::ReloadList()
{
	ValidateFontList();

	// Keep the atlas fonts that are already loaded. This is what makes a refresh
	// safe while the counter is displaying one of them.
	std::vector<std::pair<std::string, ImFont*>> loaded;
	for (const FontEntry& entry : fonts)
		if (entry.font != nullptr)
			loaded.emplace_back(entry.path, entry.font);

	knownPaths = ScanFontPaths();
	fonts.clear();

	for (const std::string& path : knownPaths)
	{
		FontEntry fontEntry;
		fontEntry.name = std::filesystem::path(path).stem().string();
		fontEntry.path = path;
		fontEntry.font = nullptr;

		for (const auto& old : loaded)
		{
			if (old.first == path)
			{
				fontEntry.font = old.second;
				break;
			}
		}

		fonts.push_back(std::move(fontEntry));
	}

	std::sort(fonts.begin(), fonts.end(),
		[](const FontEntry& a, const FontEntry& b) { return a.name < b.name; });

	if (currentFont >= fonts.size() && !fonts.empty())
		currentFont = fonts.size() - 1;

	// A font copied into the folder while Comet is running is added to the atlas
	// immediately, so picking it from the list works without a restart.
	if (atlas != nullptr)
	{
		for (auto& entry : fonts)
			if (entry.font == nullptr)
				LoadFont(atlas, defaultFontSize, entry.path);
	}
}

bool FontList::Refresh()
{
	ValidateFontList();

	const std::vector<std::string> paths = ScanFontPaths();
	if (paths == knownPaths) return false;

	ReloadList();
	return true;
}

void FontList::ValidateFontList()
{
	if (!Utils::FolderExists(FONT_FOLDER))
	{
		CreateDefaultFontsFolder(true);
	}
}

void FontList::CreateDefaultFontsFolder(bool makeFolder)
{
	if (makeFolder)
	{
		std::filesystem::create_directories(FONT_FOLDER);
	}
}

ImFont* FontList::FindFont(const std::string& path)
{
	if (path.empty()) return nullptr;

	for (auto& entry : fonts)
		if (entry.path == path)
			return entry.font;

	return nullptr;
}

ImFont* FontList::LoadFont(ImFontAtlas* atlas, float defaultFontSize, const std::string& path)
{
	if (atlas == nullptr || path.empty()) return nullptr;

	// A locked atlas can't take new fonts; that only happens when the backend can't
	// update textures by itself, and then the new font waits for the next start.
	if (atlas->Locked) return nullptr;

	for (auto& entry : fonts)
	{
		if (entry.path != path) continue;

		if (entry.font != nullptr) return entry.font;
		if (!Utils::FileExists(path)) return nullptr;

		ImFontConfig cfg;
		cfg.Flags |= ImFontFlags_NoLoadError;

		entry.font = atlas->AddFontFromFileTTF(path.c_str(), defaultFontSize, &cfg);
		if (entry.font == nullptr)
		{
			std::cout << "Failed to load font from path: " << path << std::endl;
			return nullptr;
		}

		Fonts::MergeI18nFonts(defaultFontSize);
		return entry.font;
	}

	return nullptr;
}

void FontList::RegisterFontsIntoAtlas(ImFontAtlas* atlas, float defaultFontSize)
{
	if (!atlas) return;

	this->atlas = atlas;
	this->defaultFontSize = defaultFontSize;

	for (auto& entry : fonts)
	{
		if (entry.path.empty()) continue;
		if (entry.font != nullptr) continue;

		LoadFont(atlas, defaultFontSize, entry.path);
	}
}
