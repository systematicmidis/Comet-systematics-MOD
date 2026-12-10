#pragma once

#include <string>
#include <vector>

struct ImFont;
struct ImFontAtlas;

inline const char* FONT_FOLDER = "assets/fonts";

struct FontEntry
{
	std::string name = "Default Font";
	std::string path = "";
	ImFont* font = nullptr;
};

class FontList
{
public:
	FontList();

	// Rebuilds the list from assets/fonts. Fonts that were already loaded keep their
	// atlas entry, so refreshing does not reset the one the counter uses.
	void ReloadList();

	// Returns true when a font was added to or removed from assets/fonts since the
	// last scan. The settings page calls this while it is open so a newly copied font
	// appears without restarting Comet.
	bool Refresh();

	void ValidateFontList();

	std::vector<FontEntry>& GetFonts() { return fonts; }

	// Finds a loaded font by path; null when that font isn't loaded.
	ImFont* FindFont(const std::string& path);

	// Must be called before ImGui builds its font atlas (typically during early startup).
	void RegisterFontsIntoAtlas(ImFontAtlas* atlas, float defaultFontSize);

private:
	std::vector<FontEntry> fonts{};
	std::vector<std::string> knownPaths{};
	ImFontAtlas* atlas = nullptr;
	float defaultFontSize = 18.0f;
	size_t currentFont = 0;
	FontEntry defaultFontEntry{};

	void CreateDefaultFontsFolder(bool makeFolder = true);
	std::vector<std::string> ScanFontPaths();

	// Adds one font to the atlas, plus its CJK fallback. Returns null while the atlas
	// is locked (a backend without dynamic textures) or when the file can't load.
	ImFont* LoadFont(ImFontAtlas* atlas, float defaultFontSize, const std::string& path);
};
