#pragma once

#include <string>
#include <string_view>
#include "Comet.h"

enum VersionStage : int
{
	ALPHA = 0,
	BETA,
	RELEASE
};

struct Version
{
	int major;
	int minor;
	int patch;
	VersionStage stage = RELEASE;

	auto operator<=>(const Version& other) const = default;

	static Version Parse(std::string_view str);
	const std::string ToString() const;
};

class UpdateChecker
{
public:
	enum UpdateStatus
	{
		UP_TO_DATE,
		UPDATE_AVAILABLE,
		CHECK_ERROR
	};

	// The branches offered by Help > Check for Updates.
	enum class Source
	{
		Official = 0,     // MrCHB1/Comet, master
		SystematicsMOD    // systematicmidis/Comet-systematics-MOD, main
	};

	struct SourceInfo
	{
		const char* name;     // label shown in the dialog
		const char* repo;     // owner/name on GitHub
		const char* branch;
		const char* repoUrl;
	};

	struct UpdateCheckResult
	{
		UpdateStatus status = UP_TO_DATE;
		std::string githubUrl;
		// Extra lines for the dialog: the release that is available, or the newest commit seen.
		std::string detail;
	};

	// The exact source tree of the branch as it is right now, for building an update locally.
	struct SourcePackage
	{
		bool ok = false;
		std::string sha;
		std::string zipUrl; // codeload archive of that commit
		std::string error;
	};

	static SourcePackage ResolvePackage(Source source);

	// The prebuilt files attached to the newest release, for when a build is not wanted. The win64
	// zip is fetched first: it holds the DLLs the exe loads at start, so the updater can check the
	// folder Comet runs from before it installs anything. The exe asset is fetched next. Its own
	// name says which build it is (Comet-Release.exe or Comet-Debug.exe), but both are installed
	// under the same name, Comet.exe.
	struct ReleaseExe
	{
		bool ok = false;
		std::string tag;
		std::string pageUrl;
		// The whole win64 folder as a zip, e.g. Comet-Systematics-MOD-v2.0.1-win64.zip.
		std::string archiveName;
		std::string archiveUrl;
		// The asset's own name, which is the build type.
		std::string exeName;
		std::string exeUrl;
		// The name it is installed as, for both build types.
		std::string installedName;
		std::string error;
	};

	static ReleaseExe ResolveReleaseExe(Source source, bool debug);

	// The newest release on the source's repository, whether or not it is newer than this
	// build.
	struct ReleaseInfo
	{
		bool hasRelease = false; // GitHub answered and the repository has a release
		Version version{};
		std::string tag;
		std::string pageUrl;
		std::string error;      // only set when the release list could not be read
	};

	// Reads every release instead of /releases/latest, because that endpoint leaves out
	// releases marked as a pre-release (such as a big new version's first build). A 2.0.0
	// published that way would otherwise never be offered to the 1.11.x builds.
	static ReleaseInfo ResolveLatestRelease(Source source);

	// The repository a build checks by default: this build is the MOD fork, and offering
	// the other Comet's releases would replace the MOD with something else.
	static constexpr Source DEFAULT_SOURCE =
#ifdef COMET_MOD_BUILD
		Source::SystematicsMOD;
#else
		Source::Official;
#endif

	static constexpr int SOURCE_COUNT = 2;
	static const SourceInfo& GetSourceInfo(Source source);

	UpdateChecker() = default;
	UpdateCheckResult CheckForUpdate(Source source);
private:
	Version currVersion = Version::Parse(COMET_VERSION);
};
