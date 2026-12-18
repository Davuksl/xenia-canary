/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2025 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */
#include <algorithm>
#include <atomic>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iomanip>
#include <iostream>
#include <limits>
#include <memory>
#include <sstream>
#include <string>
#include <string_view>

#include "third_party/crypto/sha256.h"
#include "third_party/fmt/include/fmt/format.h"
#include "third_party/rapidjson/include/rapidjson/document.h"
#include "third_party/rapidjson/include/rapidjson/rapidjson.h"

// clang-format off
// We want to include platform.h first to define NOMINMAX to prevent window.h
// from defining the macros.
#include "xenia/base/platform.h"
#include "third_party/libcurl/include/curl/curl.h"
// clang-format on

#include "version.h"
#include "xenia/app/updater.h"
#include "xenia/base/logging.h"
#include "xenia/base/utf8.h"
#include "xenia/kernel/util/curl_utils.h"
#include "xenia/kernel/xnet.h"

namespace xe {
namespace app {
namespace {

constexpr uint32_t kRequestError = std::numeric_limits<uint32_t>::max();

struct DownloadTarget {
  std::ofstream* file;
  sha256::SHA256* sha256;
};

size_t WriteResponseToFileCallback(void* contents, size_t size, size_t nmemb,
                                   void* userp) {
  if (size != 0 && nmemb > std::numeric_limits<size_t>::max() / size) {
    return 0;
  }

  const size_t total_size = size * nmemb;
  if (total_size >
      static_cast<size_t>(std::numeric_limits<std::streamsize>::max())) {
    return 0;
  }

  auto* target = static_cast<DownloadTarget*>(userp);
  target->file->write(static_cast<const char*>(contents),
                      static_cast<std::streamsize>(total_size));

  if (!*target->file) {
    return 0;
  }

  target->sha256->add(contents, total_size);
  return total_size;
}

}  // namespace

Updater::Updater(const std::string& owner, const std::string& repo)
    : owner_(owner), repo_(repo) {}

uint32_t Updater::GetRequest(const std::string& endpoint,
                             std::vector<uint8_t>& response_buffer,
                             std::atomic<bool>& cancel_flag) const {
  std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> curl(curl_easy_init(),
                                                           curl_easy_cleanup);

  if (!curl) {
    return kRequestError;
  }

  ProgressCallbackData callback_data = {.cancelled = &cancel_flag};

  const bool options_set =
      xe::kernel::util::SetCurlCABundle(curl.get()) == CURLE_OK &&
      xe::kernel::util::SetCurlOptions(
          curl.get(), CURLOPT_URL, endpoint.c_str(), CURLOPT_USERAGENT,
          "xenia-canary", CURLOPT_WRITEFUNCTION, WriteResponceToMemoryCallback,
          CURLOPT_WRITEDATA, &response_buffer, CURLOPT_FOLLOWLOCATION, 1L,
          CURLOPT_NOPROGRESS, 0L, CURLOPT_XFERINFODATA, &callback_data,
          CURLOPT_XFERINFOFUNCTION, CurlProgressCallback);

  if (!options_set) {
    return kRequestError;
  }

  const CURLcode result = curl_easy_perform(curl.get());

  if (result == CURLE_ABORTED_BY_CALLBACK) {
    XELOGI("Cancelled Request!");
  }

  long response_code = 0;
  if (curl_easy_getinfo(curl.get(), CURLINFO_RESPONSE_CODE, &response_code) !=
          CURLE_OK ||
      result != CURLE_OK) {
    return kRequestError;
  }

  return static_cast<uint32_t>(response_code);
}

#if XE_PLATFORM_WIN32
// Paths come from the working directory. Only a numeric PID and a verified
// hexadecimal digest are interpolated into the command.
static bool ScheduleInstall(const std::string& digest) {
  wchar_t system[MAX_PATH]{};
  const auto size = GetSystemDirectoryW(system, MAX_PATH);
  if (!size || size >= MAX_PATH) return false;
  auto shell = std::filesystem::path(system) / L"WindowsPowerShell" /
               L"v1.0" / L"powershell.exe";
  std::wstring command = L"\"" + shell.wstring() +
      L"\" -NoProfile -NonInteractive -Command \"$owner=" +
      std::to_wstring(GetCurrentProcessId()) + L";$hash='" +
      std::wstring(digest.begin(), digest.end()) + LR"PS(';
$ErrorActionPreference='Stop'
$root=(Get-Location).Path
$zip=Join-Path $root ('xenia-update-'+$owner+'.zip')
$log=Join-Path $root 'xenia_canary_update.log'
$exe='xenia_canary_netplay.exe'
$files=@('steam_net\steam_api64.dll','steam_net\xenia-steam-net-broker.exe',$exe)
$changed=@()
try {
  $parent=Get-Process -Id $owner -ErrorAction SilentlyContinue
  if ($parent) { $parent.WaitForExit() }
  Add-Type -AssemblyName System.IO.Compression
  $inputFile=[IO.File]::OpenRead($zip)
  try {
    $sha=[Security.Cryptography.SHA256]::Create()
    try { $actual=[BitConverter]::ToString($sha.ComputeHash($inputFile)).Replace('-','') }
    finally { $sha.Dispose() }
    if ($actual -ne $hash) { throw 'Invalid update digest' }
    $inputFile.Position=0
    $stage=Join-Path $root ('xenia-stage-'+[guid]::NewGuid())
    [IO.Directory]::CreateDirectory((Join-Path $stage 'steam_net')) | Out-Null
    $archive=[IO.Compression.ZipArchive]::new($inputFile)
    try {
      foreach ($file in $files) {
        $entry=$archive.GetEntry($file.Replace('\','/'))
        if (!$entry) { $entry=$archive.GetEntry($file) }
        if (!$entry -or !$entry.Length) { throw 'Incomplete update' }
        $outFile=[IO.File]::Create((Join-Path $stage $file))
        try { $entry.Open().CopyTo($outFile) } finally { $outFile.Dispose() }
      }
    } finally { $archive.Dispose() }
  } finally { $inputFile.Dispose() }
  $backup=Join-Path $root ('canary_netplay_old\'+[guid]::NewGuid())
  [IO.Directory]::CreateDirectory((Join-Path $backup 'steam_net')) | Out-Null
  [IO.Directory]::CreateDirectory((Join-Path $root 'steam_net')) | Out-Null
  foreach ($file in $files) {
    $source=Join-Path $stage $file
    $dest=Join-Path $root $file
    if (!(Test-Path -LiteralPath $source -PathType Leaf)) { throw 'Incomplete update' }
    if (Test-Path -LiteralPath $dest) {
      [IO.File]::Copy($dest,(Join-Path $backup $file))
    }
  }
  foreach ($file in $files) {
    $dest=Join-Path $root $file
    $changed+=$file
    [IO.File]::Copy((Join-Path $stage $file),$dest,$true)
  }
  'Installed '+$hash+' backup '+$backup | Out-File -LiteralPath $log
} catch {
  $reason=$_.Exception.Message
  foreach ($file in $changed) {
    $saved=Join-Path $backup $file
    try {
      if (Test-Path -LiteralPath $saved) { [IO.File]::Copy($saved,(Join-Path $root $file),$true) }
    } catch { $reason+=' rollback failed for '+$file }
  }
  $reason | Out-File -LiteralPath $log
  exit 1
} finally {
  if ($stage -and ([IO.Path]::GetDirectoryName($stage) -eq $root) -and
      ([IO.Path]::GetFileName($stage) -match '^xenia-stage-[0-9a-f-]{36}$')) {
    Remove-Item -LiteralPath $stage -Recurse -Force -ErrorAction SilentlyContinue
  }
  Remove-Item -LiteralPath $zip -Force -ErrorAction SilentlyContinue
}
")PS";
  STARTUPINFOW startup{};
  startup.cb = sizeof(startup);
  PROCESS_INFORMATION process{};
  if (!CreateProcessW(shell.c_str(), command.data(), nullptr, nullptr, FALSE,
                      CREATE_NO_WINDOW, nullptr,
                      xe::filesystem::GetExecutableFolder().c_str(), &startup,
                      &process)) {
    return false;
  }
  CloseHandle(process.hThread);
  CloseHandle(process.hProcess);
  return true;
}
#endif

std::future<CheckForUpdateInfo> Updater::StartupUpdateCheckAsync(
    std::atomic<bool>& cancel_flag,
    std::function<void(CheckForUpdateInfo)> callback) const {
  auto checking_for_updates =
      std::async(std::launch::async, &Updater::StartupUpdateCheck, this,
                 std::ref(cancel_flag), callback);

  return checking_for_updates;
}

CheckForUpdateInfo Updater::StartupUpdateCheck(
    std::atomic<bool>& cancel_flag,
    std::function<void(CheckForUpdateInfo)> callback) const {
  auto update_info = CheckForUpdates(cancel_flag);

#if XE_PLATFORM_WIN32
  const auto& release = update_info.metadata;
  if (update_info.update_available && !cancel_flag &&
      std::string_view(XE_BUILD_COMMIT).size() == 40 &&
      release.commit_hash.size() == 40 && !release.windows_sha256.empty() &&
      xe::filesystem::GetExecutablePath().filename() == L"xenia_canary_netplay.exe") {
    const auto zip = xe::filesystem::GetExecutableFolder() /
        fmt::format("xenia-update-{}.zip", GetCurrentProcessId());
    if (DownloadFile(release.windows_url, zip.string(), cancel_flag,
                     [](double, double) {}, release.windows_sha256) ==
            HTTP_STATUS_CODE::HTTP_OK && !cancel_flag &&
        ScheduleInstall(release.windows_sha256)) {
      XELOGI("Updater: verified update scheduled for exit");
      update_info.update_available = false;
    }
  }
#endif
  if (callback && !cancel_flag) {
    callback(update_info);
  }

  return update_info;
}

std::future<CheckForUpdateInfo> Updater::CheckForUpdatesAsync(
    std::atomic<bool>& cancel_flag) const {
  return std::async(std::launch::async, &Updater::CheckForUpdates, this,
                    std::ref(cancel_flag));
}

CheckForUpdateInfo Updater::CheckForUpdates(
    std::atomic<bool>& cancel_flag) const {
  CheckForUpdateInfo result = {};
  auto& release = result.metadata;
  release = GetLatestReleaseCommitHash(cancel_flag);
  if (release.response_code != HTTP_STATUS_CODE::HTTP_OK) {
    XELOGW("Updater: {}/{} release request failed ({})", owner_, repo_,
           release.response_code);
    return result;
  }

  release.commit_date = release.published_date;
  XELOGI("Updater: {}/{} release {} target {}, current {}", owner_, repo_,
         release.tag, release.commit_hash, XE_BUILD_COMMIT_SHORT);
  if (release.commit_hash == XE_BUILD_COMMIT) {
    return result;
  }
  // Source archives have no Git history to compare against a release.
  if (std::string_view(XE_BUILD_COMMIT).size() != 40) {
    result.update_available = true;
    return result;
  }
  const auto comparison = GetChangelogBetweenCommits(
      XE_BUILD_COMMIT,
      release.commit_hash.size() == 40 ? release.commit_hash : release.tag,
      cancel_flag);
  release.response_code = comparison.response_code;
  result.update_available = comparison.response_code == HTTP_STATUS_CODE::HTTP_OK &&
                            comparison.messages.status == "ahead";
  return result;
}

#ifdef XE_PLATFORM_WIN32
std::wstring Updater::RunPowershellCommand(const std::string& command) const {
  std::wstring result;
  std::string ps_command =
      fmt::format("powershell -NoProfile -Command \"{}\"", command);

  std::wstring ps_commandw = std::wstring(ps_command.begin(), ps_command.end());

  FILE* pipe = _wpopen(ps_commandw.c_str(), L"rt, ccs=UNICODE");
  if (!pipe) {
    return result;
  }

  wchar_t buffer[512];  // Could be set to smaller value
  while (fgetws(buffer, sizeof(buffer) / sizeof(wchar_t), pipe)) {
    result += buffer;
  }
  _pclose(pipe);
  return result;
}

bool Updater::IsAnotherInstanceRunning() const {
  const auto executable_path = xe::filesystem::GetExecutablePath();
  const auto executable_filename =
      executable_path.filename().replace_extension("").string();

  // Check if the same executable is running in another instance
  std::string ps_command = fmt::format(
      "Get-Process {} | Where-Object Path -EQ {} | Select-Object "
      "-ExpandProperty Id",
      executable_filename, executable_path);

  std::wstring output = RunPowershellCommand(ps_command);

  uint32_t current_pid = GetCurrentProcessId();

  std::wistringstream ss(output);
  std::wstring line;
  uint32_t instance_count = 0;

  while (ss >> line) {
    try {
      uint32_t pid = std::stoul(line);

      if (pid != current_pid) {
        instance_count++;
      }
    } catch (...) {
      // Ignoring non id lines (if they appear)
    }
  }

  return instance_count > 0;
}
#endif

UpdateMetadata Updater::GetLatestReleaseCommitHash(
    std::atomic<bool>& cancel_flag) const {
  UpdateMetadata update_metadata = {};

  std::vector<uint8_t> response_buffer = {};

  const std::string endpoint = fmt::format(
      "https://api.github.com/repos/{}/{}/releases/latest", owner_, repo_);

  uint32_t response_code = GetRequest(endpoint, response_buffer, cancel_flag);

  update_metadata.response_code = response_code;

  if (response_code != HTTP_STATUS_CODE::HTTP_OK) {
    return update_metadata;
  }

  const std::string response_data =
      std::string(response_buffer.cbegin(), response_buffer.cend());

  rapidjson::Document document;
  document.Parse(response_data.c_str());

  if (document.HasParseError() || !document.IsObject()) {
    update_metadata.response_code = kRequestError;
    return update_metadata;
  }

  if (!document.HasMember("tag_name") || !document["tag_name"].IsString()) {
    update_metadata.response_code = kRequestError;
    return update_metadata;
  }

  update_metadata.tag = document["tag_name"].GetString();

  if (document.HasMember("published_at") &&
      document["published_at"].IsString()) {
    update_metadata.published_date =
        FormatDate(document["published_at"].GetString()).c_str();
  }

  if (document.HasMember("target_commitish") &&
      document["target_commitish"].IsString()) {
    update_metadata.commit_hash = document["target_commitish"].GetString();
  }

  if (document.HasMember("assets") && document["assets"].IsArray()) {
    const auto name = "Xenia-Canary-Netplay-" + update_metadata.tag +
                      "-Windows-x64.zip";
    const auto url = fmt::format("https://github.com/{}/{}/releases/download/{}/{}",
                                 owner_, repo_, update_metadata.tag, name);
    for (const auto& asset : document["assets"].GetArray()) {
      if (!asset.IsObject() || !asset.HasMember("name") ||
          !asset["name"].IsString() || name != asset["name"].GetString() ||
          !asset.HasMember("browser_download_url") ||
          !asset["browser_download_url"].IsString() ||
          url != asset["browser_download_url"].GetString() ||
          !asset.HasMember("digest") || !asset["digest"].IsString()) {
        continue;
      }
      const std::string digest = asset["digest"].GetString();
      if (digest.starts_with("sha256:") && digest.size() == 71 &&
          digest.find_first_not_of("0123456789abcdef", 7) == std::string::npos) {
        update_metadata.windows_url = url;
        update_metadata.windows_sha256 = digest.substr(7);
      }
    }
  }
  return update_metadata;
}

std::string Updater::FormatDate(const std::string& iso_date) const {
  std::istringstream ss(iso_date);
  std::tm time = {};

  ss >> std::get_time(&time, "%Y-%m-%dT%H:%M:%SZ");

  if (ss.fail()) {
    return "";
  }

  return fmt::format("{:%b %d, %Y}", time);
}

std::future<uint32_t> Updater::DownloadLatestReleaseAsync(
    const std::string& asset_name, const std::string& output_path,
    std::atomic<bool>& cancel_flag,
    std::function<void(double, double)> progress_callback) {
  auto download_release = std::async(
      std::launch::async, &Updater::DownloadLatestRelease, this, asset_name,
      output_path, std::ref(cancel_flag), progress_callback);

  return download_release;
}

uint32_t Updater::DownloadLatestRelease(
    const std::string& asset_name, const std::string& output_path,
    std::atomic<bool>& cancel_flag,
    std::function<void(double, double)> progress_callback) const {
  std::vector<uint8_t> response_buffer = {};

  const std::string endpoint = fmt::format(
      "https://api.github.com/repos/{}/{}/releases/latest", owner_, repo_);

  uint32_t response_code = GetRequest(endpoint, response_buffer, cancel_flag);

  if (response_code != HTTP_STATUS_CODE::HTTP_OK) {
    return response_code;
  }

  const std::string response_data =
      std::string(response_buffer.cbegin(), response_buffer.cend());

  rapidjson::Document document;
  document.Parse(response_data.c_str());

  if (document.HasParseError() || !document.IsObject()) {
    return kRequestError;
  }

  if (!document.HasMember("assets") || !document["assets"].IsArray()) {
    XELOGE("Invalid JSON or no assets.", output_path);
    return kRequestError;
  }

  if (!document.HasMember("tag_name") || !document["tag_name"].IsString()) {
    return kRequestError;
  }
  const std::string windows_zip = fmt::format(
      "Xenia-Canary-Netplay-{}-Windows-x64.zip", document["tag_name"].GetString());
  std::string asset_url;
  std::string expected_sha256;

  for (const auto& asset : document["assets"].GetArray()) {
    if (!asset.IsObject()) {
      continue;
    }

    if (asset.HasMember("name") && asset["name"].IsString() &&
        (asset["name"].GetString() == asset_name ||
         (asset_name == "xenia_canary_netplay_windows.zip" &&
          asset["name"].GetString() == windows_zip)) &&
        asset.HasMember("browser_download_url") &&
        asset["browser_download_url"].IsString()) {
      asset_url = asset["browser_download_url"].GetString();

      constexpr std::string_view kSha256Prefix = "sha256:";
      if (asset.HasMember("digest") && asset["digest"].IsString()) {
        const std::string_view digest = asset["digest"].GetString();

        if (digest.starts_with(kSha256Prefix)) {
          expected_sha256 = digest.substr(kSha256Prefix.size());
        }
      }
      break;
    }
  }

  if (asset_url.empty()) {
    XELOGE("Asset '{}' not found in latest release.", asset_name);
    return kRequestError;
  }

  if (expected_sha256.empty()) {
    XELOGW("Asset '{}' has no SHA-256 digest, skipping verification.",
           asset_name);
  }

  return DownloadFile(asset_url, output_path, cancel_flag, progress_callback,
                      expected_sha256);
}

uint32_t Updater::DownloadFile(
    const std::string& file_endpoint, const std::string& output_path,
    std::atomic<bool>& cancel_flag,
    std::function<void(double, double)> progress_callback,
    const std::string& expected_sha256) const {
  std::filesystem::path temporary_path(output_path);
  temporary_path += ".part";
  std::ofstream file(temporary_path, std::ios::binary | std::ios::trunc);

  if (!file) {
    return kRequestError;
  }

  std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> curl(curl_easy_init(),
                                                           curl_easy_cleanup);

  if (!curl) {
    file.close();
    std::error_code ec;
    std::filesystem::remove(temporary_path, ec);
    return kRequestError;
  }

  ProgressCallbackData callback_data = {.progress_callback = progress_callback,
                                        .cancelled = &cancel_flag};

  sha256::SHA256 sha256;
  DownloadTarget target = {.file = &file, .sha256 = &sha256};

  const bool options_set =
      xe::kernel::util::SetCurlCABundle(curl.get()) == CURLE_OK &&
      xe::kernel::util::SetCurlOptions(
          curl.get(), CURLOPT_URL, file_endpoint.c_str(), CURLOPT_USERAGENT,
          "xenia-canary", CURLOPT_FOLLOWLOCATION, 1L, CURLOPT_WRITEFUNCTION,
          WriteResponseToFileCallback, CURLOPT_WRITEDATA, &target,
          CURLOPT_NOPROGRESS, 0L, CURLOPT_XFERINFODATA, &callback_data,
          CURLOPT_XFERINFOFUNCTION, CurlProgressCallback,
          CURLOPT_LOW_SPEED_LIMIT, 1024L, CURLOPT_LOW_SPEED_TIME, 30L);

  if (!options_set) {
    file.close();
    std::error_code ec;
    std::filesystem::remove(temporary_path, ec);
    return kRequestError;
  }

  const CURLcode result = curl_easy_perform(curl.get());

  long response_code = 0;
  const CURLcode info_result =
      curl_easy_getinfo(curl.get(), CURLINFO_RESPONSE_CODE, &response_code);

  if (result == CURLE_ABORTED_BY_CALLBACK) {
    XELOGI("Download cancelled!");
  }

  file.flush();
  const bool file_ok = file.good();
  file.close();

  if (result != CURLE_OK || info_result != CURLE_OK || !file_ok ||
      response_code != HTTP_STATUS_CODE::HTTP_OK) {
    std::error_code ec;
    std::filesystem::remove(temporary_path, ec);

    if (result != CURLE_OK || info_result != CURLE_OK || !file_ok) {
      return kRequestError;
    }

    return static_cast<uint32_t>(response_code);
  }

  if (!expected_sha256.empty()) {
    const std::string actual_sha256 = sha256.getHash();

    if (!xe::utf8::equal_case(expected_sha256, actual_sha256)) {
      XELOGE("Download SHA-256 mismatch: expected {}, got {}", expected_sha256,
             actual_sha256);
      std::error_code ec;
      std::filesystem::remove(temporary_path, ec);
      return kRequestError;
    }

    XELOGI("Download SHA-256 verified: {}", actual_sha256);
  }

  std::error_code ec;
  std::filesystem::remove(output_path, ec);

  if (ec) {
    std::filesystem::remove(temporary_path, ec);
    return kRequestError;
  }

  std::filesystem::rename(temporary_path, output_path, ec);

  if (ec) {
    std::filesystem::remove(temporary_path, ec);
    return kRequestError;
  }

  return static_cast<uint32_t>(response_code);
}

ChangelogInfo Updater::GetRecentCommitMessages(const std::string& branch,
                                               std::atomic<bool>& cancel_flag,
                                               uint32_t count) const {
  ChangelogInfo changelog_info = {};
  std::vector<uint8_t> response_buffer = {};

  const std::string endpoint = fmt::format(
      "https://api.github.com/repos/{}/{}/commits?sha={}&per_page={}", owner_,
      repo_, branch, count);

  uint32_t response_code = GetRequest(endpoint, response_buffer, cancel_flag);

  if (response_code != HTTP_STATUS_CODE::HTTP_OK) {
    changelog_info.response_code = response_code;
    return changelog_info;
  }

  const std::string response_data =
      std::string(response_buffer.cbegin(), response_buffer.cend());

  std::string json_wrapper =
      fmt::format(R"({{"commits": {}}})", response_data.c_str());

  response_buffer.resize(json_wrapper.size());

  std::memcpy(response_buffer.data(), json_wrapper.c_str(),
              json_wrapper.size());

  CommitMessages commit_messages = ParseCommitMessages(response_buffer);

  if (!commit_messages.success) {
    changelog_info.response_code = kRequestError;
    return changelog_info;
  }

  std::reverse(commit_messages.messages.begin(),
               commit_messages.messages.end());

  changelog_info.messages = commit_messages;
  changelog_info.response_code = response_code;

  return changelog_info;
}

std::future<ChangelogInfo> Updater::GetChangelogBetweenCommitsAsync(
    const std::string& base_commit, const std::string& head_commit,
    std::atomic<bool>& cancel_flag) const {
  auto changelog =
      std::async(std::launch::async, &Updater::GetChangelogBetweenCommits, this,
                 base_commit, head_commit, std::ref(cancel_flag));

  return changelog;
}

ChangelogInfo Updater::GetChangelogBetweenCommits(
    const std::string& base_commit, const std::string& head_commit,
    std::atomic<bool>& cancel_flag) const {
  ChangelogInfo changelog_info = {};
  std::vector<uint8_t> response_buffer = {};

  const std::string endpoint =
      fmt::format("https://api.github.com/repos/{}/{}/compare/{}...{}", owner_,
                  repo_, base_commit, head_commit);

  uint32_t response_code = GetRequest(endpoint, response_buffer, cancel_flag);

  if (response_code != HTTP_STATUS_CODE::HTTP_OK) {
    changelog_info.response_code = response_code;
    return changelog_info;
  }

  // Max 250 commits returned by compare API
  CommitMessages commit_messages = ParseCommitMessages(response_buffer);

  if (!commit_messages.success) {
    changelog_info.response_code = kRequestError;
    return changelog_info;
  }

  std::reverse(commit_messages.messages.begin(),
               commit_messages.messages.end());

  changelog_info.messages = commit_messages;
  changelog_info.response_code = response_code;

  return changelog_info;
}

CommitMessages Updater::ParseCommitMessages(
    const std::vector<uint8_t>& response_buffer) const {
  CommitMessages data = {};

  const std::string response_data =
      std::string(response_buffer.cbegin(), response_buffer.cend());

  rapidjson::Document document;
  document.Parse(response_data.c_str());

  if (document.HasParseError() || !document.IsObject()) {
    data.success = false;
    return data;
  }

  if (!document.IsObject() || !document.HasMember("commits")) {
    XELOGE("Invalid JSON or no commits array to parse.");
    data.success = false;
    return data;
  }

  const auto& commits = document["commits"];

  if (document.HasMember("status") && document["status"].IsString()) {
    data.status = document["status"].GetString();
  }

  if (!commits.IsArray()) {
    data.success = false;
    return data;
  }

  for (const auto& commit : commits.GetArray()) {
    if (commit.IsObject() && commit.HasMember("commit") &&
        commit["commit"].IsObject() && commit["commit"].HasMember("message") &&
        commit["commit"]["message"].IsString()) {
      std::string msg = commit["commit"]["message"].GetString();
      data.messages.push_back(msg);
    }
  }

  data.success = true;

  return data;
}

bool Updater::UpdateAndRestart(const std::filesystem::path& zip_path) {
  std::error_code ec;

  if (zip_path.empty()) {
    return false;
  }

  if (!std::filesystem::exists(zip_path, ec) || ec) {
    return false;
  }

  const auto executable_path = xe::filesystem::GetExecutablePath();
  const auto executable_filename = executable_path.filename().string();
  const auto executable_parent = xe::filesystem::GetExecutableFolder();

  std::string update_script_filename = "";

#ifdef XE_PLATFORM_WIN32
  update_script_filename = "updater.bat";
#elif XE_PLATFORM_LINUX
  update_script_filename = "updater.sh";
#endif

  const auto update_script_path = executable_parent / update_script_filename;
  const auto zip_filename = zip_path.filename().string();

  const auto update_log_filename = "xenia_canary_update.log";
  const auto backup_folder_name = "canary_netplay_old";

  if (std::filesystem::exists(update_script_path, ec) && !ec) {
    std::filesystem::remove(update_script_path, ec);
  }

  if (ec) {
    return false;
  }

  std::string script_content = "";

// Scripts for completing the automatic update process.
#ifdef XE_PLATFORM_WIN32
  const DWORD current_process_id = GetCurrentProcessId();

  script_content = fmt::format(
      "@echo off\n"
      "set LOG_FILE=\"{1}\\{5}\"\n"
      "echo [INF] Starting Xenia update script > %LOG_FILE%\n"
      "echo [INF] Changed to extract directory >> %LOG_FILE%\n"
      "cd \"{1}\"\n"
      "echo [INF] Waiting for Xenia process to exit >> %LOG_FILE%\n"
      "set ps_stop_instances=powershell -ExecutionPolicy RemoteSigned -Command "
      "\"Get-Process (Get-Item '{2}').Basename | Where-Object Path -eq '{2}' | "
      "ForEach-Object {{ if ($_.Id -eq {7}) {{ Wait-Process -id {7} }} else {{ "
      "Stop-Process -id $_.Id; Wait-Process -id $_.Id }}}}\"\n"
      "call %ps_stop_instances%\n"
      "echo [INF] Xenia process has exited >> %LOG_FILE%\n"
      "echo [INF] Cleaning and creating backup folder >> %LOG_FILE%\n"
      "if exist \"{1}\\{6}\" rd /s /q \"{1}\\{6}\"\n"
      "mkdir     \"{1}\\{6}\"\n"
      "echo [INF] Backing up old executable: {2} >> %LOG_FILE%\n"
      "copy /y \"{2}\" \"{1}\\{6}\\{0}\" >> %LOG_FILE% 2>&1\n"
      "echo [INF] Extracting Xenia update... >> %LOG_FILE%\n"
      "echo [INF] Attempting tar extraction of {3} >> %LOG_FILE%\n"
      "tar -xf {3} >> %LOG_FILE% 2>&1\n"
      "if errorlevel 1 (\n"
      "  echo [WRN] tar extraction failed, trying PowerShell >> "
      "%LOG_FILE%\n"
      "  powershell -ExecutionPolicy RemoteSigned -Command "
      "\"$ErrorActionPreference "
      "= 'Stop'; try {{ if (-not (Get-Command Expand-Archive -ErrorAction "
      "SilentlyContinue)) {{ throw 'Expand-Archive not available' }}; "
      "Expand-Archive -Path '{4}' -DestinationPath '{1}' -Force -ErrorAction "
      "Stop; if ($Error.Count -gt 0) {{ exit 1 }}; exit 0 }} catch {{ "
      "Write-Host 'PowerShell extraction failed:' $_.Exception.Message; exit 1 "
      "}}\" >> %LOG_FILE% 2>&1\n"
      "  if errorlevel 1 (\n"
      "    echo [ERR] Both tar and PowerShell extraction "
      "failed >> %LOG_FILE%\n"
      "    echo [INF] Relaunching Xenia with update failed flag >> "
      "%LOG_FILE%\n"
      "    start \"\" \"{2}\" --updated=false\n"
      "    del \"%~f0\"\n"
      "    exit /b 1\n"
      "  ) else (\n"
      "    echo [INF] PowerShell extraction succeeded >> %LOG_FILE%\n"
      "  )\n"
      ") else (\n"
      "  echo [INF] tar extraction succeeded >> %LOG_FILE%\n"
      ")\n"
      "echo [INF] Starting updated Xenia executable >> %LOG_FILE%\n"
      "start \"\" \"{2}\" --updated=true\n"
      "echo [INF] Deleting zip file: {4} >> %LOG_FILE%\n"
      "del \"{4}\" >> %LOG_FILE% 2>&1\n"
      "echo [INF] Update script completed successfully >> "
      "%LOG_FILE%\n"
      "del \"%~f0\"\n",
      executable_filename,  // {0}
      executable_parent,    // {1}
      executable_path,      // {2}
      zip_filename,         // {3}
      zip_path,             // {4}
      update_log_filename,  // {5}
      backup_folder_name,   // {6}
      current_process_id    // {7}
  );
#elif XE_PLATFORM_LINUX
  script_content = fmt::format(
      "#!/bin/bash\n"
      "\n"
      "EXECUTABLE_NAME=\"{0}\"                   \t# final executable name\n"
      "EXECUTABLE_PATH=\"$(dirname \"$(realpath \"$0\")\")/$EXECUTABLE_NAME\"\n"
      "ARCHIVE_FILE=\"{1}\"          \t\t\t# archive file\n"
      "LOG_FILE=\"$(dirname \"$(realpath \"$0\")\")/{2}\"\n"
      "BACKUP_DIR=\"$(dirname \"$(realpath \"$0\")\")/{3}\"\n"
      "\n"
      "echo \"[INF] Starting Xenia update script\" > \"$LOG_FILE\"\n"
      "\n"
      "cd \"$(dirname \"$(realpath \"$0\")\")\" || exit 1\n"
      "\n"
      "# Check if unzip is installed before doing anything else\n"
      "if ! command -v unzip &> /dev/null; then\n"
      "    echo \"[ERR] unzip is not installed\"\n"
      "    echo \"[INF] Relaunching Xenia with update failed flag\" >> "
      "\"$LOG_FILE\"\n"
      "    \"$EXECUTABLE_PATH\" --updated=false &\n"
      "    rm -- \"$0\"\n"
      "    exit 1\n"
      "fi\n"
      "\n"
      "echo \"[INF] Cleaning and creating backup folder\" >> \"$LOG_FILE\"\n"
      "rm -rf \"$BACKUP_DIR\"\n"
      "mkdir -p \"$BACKUP_DIR\"\n"
      "\n"
      "echo \"[INF] Backing up old executable\" >> \"$LOG_FILE\"\n"
      "if [ -f \"$EXECUTABLE_PATH\" ]; then\n"
      "  cp \"$EXECUTABLE_PATH\" \"$BACKUP_DIR/$EXECUTABLE_NAME\" >> "
      "\"$LOG_FILE\" 2>&1\n"
      "fi\n"
      "\n"
      "# Extract the archive, overwriting existing files\n"
      "echo \"[INF] Extracting archive: $ARCHIVE_FILE\" >> "
      "\"$LOG_FILE\"\n"
      "if ! unzip -o \"$ARCHIVE_FILE\" >> \"$LOG_FILE\" 2>&1; then\n"
      "  echo \"[INF] Relaunching Xenia with update failed flag\" >> "
      "\"$LOG_FILE\"\n"
      "  \"$EXECUTABLE_PATH\" --updated=false &\n"
      "  rm -- \"$0\"\n"
      "  exit 1\n"
      "fi\n"
      "\n"
      "# Start updated executable\n"
      "echo \"[INF] Starting updated Xenia executable\" >> \"$LOG_FILE\"\n"
      "\"$EXECUTABLE_PATH\" --updated=true &\n"
      "\n"
      "# Remove archive and self-delete\n"
      "echo \"[INF] Deleting archive file: $ARCHIVE_FILE\" >> \"$LOG_FILE\"\n"
      "rm -f \"$ARCHIVE_FILE\" >> \"$LOG_FILE\" 2>&1\n"
      "\n"
      "echo \"[INF] Update script completed successfully\" >> \"$LOG_FILE\"\n"
      "rm -- \"$0\"",
      executable_filename, zip_filename, update_log_filename,
      backup_folder_name);
#endif

  std::ofstream update_script_file(update_script_path);

  if (!update_script_file.is_open()) {
    return false;
  }

  update_script_file << script_content;

  if (update_script_file.fail()) {
    update_script_file.close();
    return false;
  }

  update_script_file.close();

#ifdef XE_PLATFORM_WIN32
  SHELLEXECUTEINFO ShExecInfo = {};

  const std::wstring update_script_path_wstr_ = update_script_path.wstring();
  const wchar_t* update_script_path_wstr_ptr = update_script_path_wstr_.c_str();

  ShExecInfo.cbSize = sizeof(SHELLEXECUTEINFO);
  ShExecInfo.lpFile = update_script_path_wstr_ptr;
  ShExecInfo.nShow = SW_HIDE;

  return ShellExecuteEx(&ShExecInfo);
#elif XE_PLATFORM_LINUX
  std::filesystem::permissions(update_script_filename,
                               std::filesystem::perms::owner_exec |
                                   std::filesystem::perms::group_exec |
                                   std::filesystem::perms::others_exec,
                               std::filesystem::perm_options::add);

  std::string exec = fmt::format("./{}", update_script_filename);
  // Doesn't return
  execlp("/bin/bash", "/bin/bash", "-c", exec.c_str(), nullptr);
  return false;
#endif
}

}  // namespace app
}  // namespace xe
