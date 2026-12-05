#include "UpdateChecker.h"
#include <string_view>
#include <curl/curl.h>
#include <nlohmann/json.hpp>
#include <sstream>
#include <algorithm>
#include <cstdio>
#include <cstring>

namespace
{
	const UpdateChecker::SourceInfo SOURCES[UpdateChecker::SOURCE_COUNT] = {
		{ "Default branch (MrCHB1/Comet - master)", "MrCHB1/Comet", "master", "https://github.com/MrCHB1/Comet" },
		{ "Systematics MOD branch (systematicmidis/Comet-systematics-MOD - main)", "systematicmidis/Comet-systematics-MOD", "main", "https://github.com/systematicmidis/Comet-systematics-MOD" }
	};

	struct HttpResponse
	{
		CURLcode code = CURLE_OK;
		long status = 0;
		std::string body;
	};

	size_t WriteResponse(char* ptr, size_t size, size_t nmemb, void* userdata)
	{
		auto* str = static_cast<std::string*>(userdata);
		str->append(ptr, size * nmemb);
		return size * nmemb;
	}

	HttpResponse HttpGet(const std::string& url)
	{
		HttpResponse response;

		CURL* curl = curl_easy_init();
		if (curl == nullptr)
		{
			response.code = CURLE_FAILED_INIT;
			return response;
		}

		curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
		curl_easy_setopt(curl, CURLOPT_USERAGENT, "Comet");
		curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
		curl_easy_setopt(curl, CURLOPT_TIMEOUT, 10L);
		curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 5L);
		curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, WriteResponse);
		curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response.body);

		response.code = curl_easy_perform(curl);
		curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &response.status);
		curl_easy_cleanup(curl);

		return response;
	}

	// __DATE__ is "Oct 30 2026". Only the day matters when deciding whether a branch has newer
	// commits than this build.
	std::string BuildDate()
	{
		static const char* const monthNames[] = {
			"Jan", "Feb", "Mar", "Apr", "May", "Jun",
			"Jul", "Aug", "Sep", "Oct", "Nov", "Dec"
		};

		char monthName[4] = {};
		int day = 0;
		int year = 0;
		if (std::sscanf(__DATE__, "%3s %d %d", monthName, &day, &year) != 3)
			return {};

		int month = 0;
		for (int i = 0; i < 12; i++)
		{
			if (std::strcmp(monthName, monthNames[i]) == 0)
			{
				month = i + 1;
				break;
			}
		}

		if (month == 0)
			return {};

		char text[16];
		std::snprintf(text, sizeof(text), "%04d-%02d-%02d", year, month, day);
		return text;
	}

	// First line of the commit message, so the dialog stays readable.
	std::string CommitSummary(const nlohmann::json& commitJson)
	{
		std::string message = commitJson.value("commit", nlohmann::json::object())
			.value("message", std::string());

		const std::size_t newline = message.find_first_of("\r\n");
		if (newline != std::string::npos)
			message.resize(newline);

		return message;
	}

	bool IsVersionTag(std::string_view tag)
	{
		return tag.size() >= 2 && (tag[0] == 'v' || tag[0] == 'V') &&
			tag[1] >= '0' && tag[1] <= '9';
	}

	struct ReleaseListing
	{
		bool ok = false;
		bool hasRelease = false;
		Version version{};
		std::string tag;
		std::string pageUrl;
		std::string error;
		nlohmann::json release;
	};

	// /releases/latest leaves out pre-releases, so a version published that way would
	// never be offered. The list is read instead and the highest release is picked from it.
	ReleaseListing FindLatestRelease(const UpdateChecker::SourceInfo& info)
	{
		ReleaseListing result;

		const HttpResponse response = HttpGet("https://api.github.com/repos/" +
			std::string(info.repo) + "/releases?per_page=30");

		if (response.code != CURLE_OK)
		{
			result.error = "Could not reach GitHub (" +
				std::string(curl_easy_strerror(response.code)) + ").";
			return result;
		}

		// A repository without releases answers 200 with an empty list. A 404 means the
		// repository itself was not found, which is equally nothing to offer.
		if (response.status == 404)
		{
			result.ok = true;
			return result;
		}

		if (response.status != 200)
		{
			result.error = "GitHub returned HTTP " + std::to_string(response.status) +
				" when asked for the releases.";
			return result;
		}

		auto json = nlohmann::json::parse(response.body, nullptr, false);
		if (json.is_discarded() || !json.is_array())
		{
			result.error = "GitHub sent back something that isn't valid JSON.";
			return result;
		}

		result.ok = true;

		for (const auto& release : json)
		{
			if (!release.is_object() || release.value("draft", false))
				continue;

			const std::string tag = release.value("tag_name", std::string());
			if (!IsVersionTag(tag))
				continue;

			const Version version = Version::Parse(tag);
			if (result.hasRelease && !(version > result.version))
				continue;

			result.hasRelease = true;
			result.version = version;
			result.tag = tag;
			result.pageUrl = release.value("html_url", std::string(info.repoUrl));
			result.release = release;
		}

		return result;
	}
}

Version Version::Parse(std::string_view str)
{
	VersionStage stage = RELEASE;

	if (str.starts_with('v')) str.remove_prefix(1);
	if (str.ends_with('a'))
	{
		stage = ALPHA;
		str.remove_suffix(1);
	}
	if (str.ends_with('b'))
	{
		stage = BETA;
		str.remove_suffix(1);
	}

	// The view points into the tag, so it is not null-terminated; sscanf needs a copy.
	const std::string numbers(str);
	Version v{};
	std::sscanf(numbers.c_str(), "%d.%d.%d", &v.major, &v.minor, &v.patch);
	v.stage = stage;

	return v;
}

const std::string Version::ToString() const
{
	std::ostringstream result;
	result << "v" << major << "." << minor << "." << patch;
	if (stage == ALPHA) result << "-Alpha";
	if (stage == BETA) result << "-Beta";
	return result.str();
}

const UpdateChecker::SourceInfo& UpdateChecker::GetSourceInfo(Source source)
{
	const int index = (int)source;
	if (index < 0 || index >= SOURCE_COUNT)
		return SOURCES[0];

	return SOURCES[index];
}

UpdateChecker::SourcePackage UpdateChecker::ResolvePackage(Source source)
{
	const SourceInfo& info = GetSourceInfo(source);
	SourcePackage package;

	const HttpResponse response = HttpGet("https://api.github.com/repos/" + std::string(info.repo) +
		"/commits/" + info.branch);

	if (response.code != CURLE_OK)
	{
		package.error = "Could not reach GitHub.";
		return package;
	}

	if (response.status != 200)
	{
		package.error = "GitHub returned HTTP " + std::to_string(response.status) + " for the " +
			std::string(info.branch) + " branch.";
		return package;
	}

	auto json = nlohmann::json::parse(response.body, nullptr, false);
	if (json.is_discarded())
	{
		package.error = "GitHub sent back something that isn't valid JSON.";
		return package;
	}

	package.sha = json.value("sha", "");
	if (package.sha.empty())
	{
		package.error = "GitHub did not return a commit for the " + std::string(info.branch) + " branch.";
		return package;
	}

	// Building the exact commit that was reported keeps a moving branch from changing mid-download.
	package.zipUrl = "https://codeload.github.com/" + std::string(info.repo) + "/zip/" + package.sha;
	package.ok = true;
	return package;
}

UpdateChecker::ReleaseInfo UpdateChecker::ResolveLatestRelease(Source source)
{
	const ReleaseListing listing = FindLatestRelease(GetSourceInfo(source));

	ReleaseInfo result;
	result.hasRelease = listing.hasRelease;
	result.version = listing.version;
	result.tag = listing.tag;
	result.pageUrl = listing.pageUrl;
	result.error = listing.error;
	return result;
}

UpdateChecker::ReleaseExe UpdateChecker::ResolveReleaseExe(Source source, bool debug)
{
	const SourceInfo& info = GetSourceInfo(source);

	ReleaseExe result;
	result.assetName = debug ? "Comet-Debug.exe" : "Comet-Release.exe";
	result.exeName = result.assetName;
	result.downloadName = result.assetName;

	const ReleaseListing listing = FindLatestRelease(info);

	if (!listing.error.empty())
	{
		result.error = listing.error;
		return result;
	}

	if (!listing.hasRelease)
	{
		result.error = std::string(info.repo) +
			" has no releases yet, so there is no prebuilt build to download. Publish the "
			"release first.";
		return result;
	}

	result.tag = listing.tag;
	result.pageUrl = listing.pageUrl;

	std::string archiveUrl;
	std::string archiveName;
	std::string exeUrl;
	std::string exeName;

	for (const auto& asset : listing.release.value("assets", nlohmann::json::array()))
	{
		if (!asset.is_object())
			continue;

		const std::string name = asset.value("name", std::string());
		const std::string url = asset.value("browser_download_url", std::string());
		if (name.empty() || url.empty())
			continue;

		// The file name is the build type. A tag or version in front of it is fine as
		// long as the name ends with the one that was asked for.
		const bool matches = name == result.assetName ||
			(name.size() > result.assetName.size() &&
				name.compare(name.size() - result.assetName.size(),
					result.assetName.size(), result.assetName) == 0);

		// A release that carries the whole win64 folder is used for a release build even
		// when it also attaches the bare exe: the assets are then updated with the exe
		// instead of keeping the old ones. A debug build always comes from its own exe,
		// because the folder holds the release build.
		if (!debug && archiveUrl.empty() && name.size() > 4 &&
			name.find("win64") != std::string::npos &&
			(name.compare(name.size() - 4, 4, ".zip") == 0 ||
				name.compare(name.size() - 4, 4, ".ZIP") == 0))
		{
			archiveUrl = url;
			archiveName = name;
		}

		if (matches && exeUrl.empty())
		{
			exeUrl = url;
			exeName = name;
		}
	}

	if (debug ? !exeUrl.empty() : !archiveUrl.empty())
	{
		result.downloadName = debug ? exeName : archiveName;
		result.downloadUrl = debug ? exeUrl : archiveUrl;
		result.archive = !debug;
		result.ok = true;
		return result;
	}

	if (!exeUrl.empty())
	{
		result.downloadName = exeName;
		result.downloadUrl = exeUrl;
		result.ok = true;
		return result;
	}

	result.error = "The newest release (" +
		(listing.tag.empty() ? std::string("untagged") : listing.tag) +
		") does not carry " + result.assetName +
		" or a win64 zip holding it. Attach it to the release.";
	return result;
}

UpdateChecker::UpdateCheckResult UpdateChecker::CheckForUpdate(Source source)
{
	const SourceInfo& info = GetSourceInfo(source);
	std::cout << "Update check begin (" << info.repo << " @ " << info.branch << ")." << std::endl;

	try
	{
#pragma region Github commit retrieval
		HttpResponse commitsResponse = HttpGet("https://api.github.com/repos/" + std::string(info.repo) + "/commits/" + info.branch);

		if (commitsResponse.code != CURLE_OK)
		{
			std::cout << "  Curl error: " << curl_easy_strerror(commitsResponse.code) << std::endl;
			return { UpdateStatus::CHECK_ERROR, info.repoUrl, "Could not reach GitHub." };
		}

		if (commitsResponse.status != 200)
		{
			std::cout << "  GitHub returned HTTP " << commitsResponse.status << "." << std::endl;
			return { UpdateStatus::CHECK_ERROR, info.repoUrl,
				"GitHub returned HTTP " + std::to_string(commitsResponse.status) + " for the " + info.branch + " branch." };
		}

		auto commitsJson = nlohmann::json::parse(commitsResponse.body, nullptr, false);
		if (commitsJson.is_discarded())
		{
			std::cout << "  Invalid JSON retrieved." << std::endl;
			return { UpdateStatus::CHECK_ERROR, info.repoUrl, "GitHub sent back something that isn't valid JSON." };
		}

		const std::string sha = commitsJson.value("sha", "");
		if (sha.empty())
		{
			std::cout << "  JSON retrieved but did not have a commit." << std::endl;
			return { UpdateStatus::CHECK_ERROR, info.repoUrl, "GitHub did not return a commit for the " + std::string(info.branch) + " branch." };
		}

		const std::string commitUrl = commitsJson.value("html_url", std::string(info.repoUrl));
		const std::string commitDate = commitsJson.value("commit", nlohmann::json::object())
			.value("author", nlohmann::json::object())
			.value("date", "");

		std::string commitLabel = sha.substr(0, std::min<std::size_t>(sha.size(), 7));
		if (commitDate.size() >= 10)
			commitLabel += " (" + commitDate.substr(0, 10) + ")";

		const std::string summary = CommitSummary(commitsJson);
		const std::string detailSuffix = summary.empty() ? std::string() : "\n" + summary;
#pragma endregion

#pragma region Github release retrieval
		const ReleaseListing listing = FindLatestRelease(info);
#pragma endregion

		// A release decides whether a released build is current. The branch's commits
		// decide only for a build newer than every release (a development build);
		// otherwise the release commit made after the build would keep nagging right
		// after installing the update.
		if (listing.ok && listing.hasRelease)
		{
			if (listing.version > currVersion)
			{
				std::cout << "  Update available: " << listing.version.ToString() << std::endl;
				return { UpdateStatus::UPDATE_AVAILABLE, listing.pageUrl,
					"A new release (" + listing.version.ToString() + ") is available." };
			}

			if (!(currVersion > listing.version))
			{
				std::cout << "  Already up to date (newest release " << listing.tag << ")." << std::endl;
				std::cout << "  Retrieved commit: " << commitLabel << " on " << info.branch << std::endl;
				std::cout << "  Build (current) version: " << COMET_VERSION << std::endl;

				return { UpdateStatus::UP_TO_DATE, listing.pageUrl,
					"Newest release: " + listing.tag };
			}
		}

		// No release past this build, so the branch's newest commit decides. A commit from the
		// same day the build was made is not treated as newer, which avoids nagging about the
		// commit the user just built from.
		const std::string buildDate = BuildDate();
		const std::string commitDay = commitDate.size() >= 10 ? commitDate.substr(0, 10) : std::string();
		if (!buildDate.empty() && !commitDay.empty() && commitDay > buildDate)
		{
			std::cout << "  Update available: commits newer than this build (" << commitLabel << ")." << std::endl;
			return { UpdateStatus::UPDATE_AVAILABLE, commitUrl,
				"New commits on " + std::string(info.branch) + ": " + commitLabel + detailSuffix };
		}

		std::cout << "  Already up to date." << std::endl;
		std::cout << "  Retrieved commit: " << commitLabel << " on " << info.branch << std::endl;
		std::cout << "  Build (current) version: " << COMET_VERSION << std::endl;

		return { UpdateStatus::UP_TO_DATE, info.repoUrl,
			"Latest commit on " + std::string(info.branch) + ": " + commitLabel + detailSuffix };
	}
	catch (const std::exception& e)
	{
		std::cout << "  Exception: " << e.what() << std::endl;
		return { UpdateStatus::CHECK_ERROR, info.repoUrl, "Something went wrong while checking for an update." };
	}
	catch (...)
	{
		std::cout << "  Something went wrong while trying to check for an update." << std::endl;
		return { UpdateStatus::CHECK_ERROR, info.repoUrl, "Something went wrong while checking for an update." };
	}
}
