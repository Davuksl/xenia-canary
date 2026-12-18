/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2025 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include <sstream>

#include "third_party/imgui/imgui_internal.h"

#include "version.h"
#include "xenia/app/emulator_window.h"
#include "xenia/app/updater_dialog.h"
#include "xenia/base/logging.h"

#ifdef XE_PLATFORM_WIN32
#include <shlobj.h>
#include <windows.h>
#else
// TODO: Cross-platform alternatives for clipboard
#endif

namespace xe {
namespace app {

void UpdaterDialog::Initialize() {
  if (auto_check_update_) {
    auto_check_update_ = false;  // Check once

    update_available_future_ = updater_->CheckForUpdatesAsync(
        cancel_request);
  }
}

UpdaterDialog::~UpdaterDialog() {
  if (download_future_.valid() && !downloaded_) {
    cancel_request = true;
  }

  if (cancel_request) {
    // Wait for the partially downloaded file to no longer be in use.
    if (download_future_.valid()) {
      download_future_.wait();
    }

    // Delete the partially downloaded file if download was cancelled
    std::error_code ec;

    if (!downloaded_file_path_.empty() &&
        std::filesystem::exists(downloaded_file_path_, ec)) {
      std::filesystem::remove(downloaded_file_path_, ec);
    }

    if (ec) {
      XELOGE(
          "Failed to delete partially downloaded file after "
          "cancellation {}: {}",
          artifact_name_, ec.message());
    }
  }
}

void UpdaterDialog::OnDraw(ImGuiIO& io) {
  if (!updater_opened_) {
    updater_opened_ = true;
    ImGui::OpenPopup("Updater");
  }

  ImGuiViewport* viewport = ImGui::GetMainViewport();
  ImVec2 center = viewport->GetCenter();

  float btn_height_padding = ImGui::GetStyle().FramePadding.x * 2.5f;
  float btn_width_padding = ImGui::GetStyle().FramePadding.x * 5.0f;

  ImGui::SetNextWindowPos(center, ImGuiCond_Always, ImVec2(0.5f, 0.5f));

#ifndef DEBUG
  if (changelog_.empty() ||
      (checked_for_updates_ && !update_check_result_.update_available)) {
    ImGui::SetNextWindowSizeConstraints(ImVec2(300, -1), ImVec2(300, -1));
  } else {
    ImGui::SetNextWindowSizeConstraints(ImVec2(450, -1), ImVec2(450, -1));
  }
#endif

  if (ImGui::BeginPopupModal(
          "Updater", &updater_opened_,
          ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoMove)) {
    ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase * 1.05f);

#ifdef DEBUG
    ImGui::Text("This is a debug build, therefore updates are unavailable.");

    ImGui::PopFont();

    ImGui::EndPopup();
  }
#else

    ImGui::BeginGroup();

    std::string update_desc = "Check for Updates";
    ImVec2 update_lbl_size = ImGui::CalcTextSize(update_desc.c_str());
    ImVec2 update_btn_size = ImVec2(update_lbl_size.x + btn_width_padding,
                                    update_lbl_size.y + btn_height_padding);

    ImGui::BeginDisabled(update_available_future_.valid() ||
                         changelog_info_future_.valid());
    if (ImGui::Button(update_desc.c_str(), update_btn_size)) {
      update_available_future_ = updater_->CheckForUpdatesAsync(
          cancel_request);
    }
    ImGui::EndDisabled();

    if (update_available_future_.valid()) {
      if (update_available_future_.wait_for(0ms) == std::future_status::ready) {
        checked_for_updates_ = true;

        update_check_result_ = update_available_future_.get();

        if (update_check_result_.update_available) {
          if (std::string_view(XE_BUILD_COMMIT).size() == 40) {
            changelog_info_future_ = updater_->GetChangelogBetweenCommitsAsync(
                XE_BUILD_COMMIT, update_check_result_.metadata.tag,
                cancel_request);
          }
        }
      }
    }

    if (changelog_info_future_.valid()) {
      if (changelog_info_future_.wait_for(0ms) == std::future_status::ready) {
        changelog_result_ = changelog_info_future_.get();

        const std::vector<std::string> commit_messages =
            changelog_result_.messages.messages;

        if (changelog_result_.messages.status == "identical") {
          compare_status_ = COMPARE_STATE::IDENTICAL;
        } else if (changelog_result_.messages.status == "ahead") {
          compare_status_ = COMPARE_STATE::AHEAD;
        } else if (changelog_result_.messages.status == "behind") {
          compare_status_ = COMPARE_STATE::BEHIND;
        } else if (changelog_result_.messages.status == "diverged") {
          compare_status_ = COMPARE_STATE::DIVERGED;
        }

        if (!commit_messages.empty()) {
          changelog_.clear();
          for (const auto& message : commit_messages) {
            changelog_.append(fmt::format("- {}\n", message));
          }
        }
      }
    }

    ImGui::EndGroup();

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    if (update_available_future_.valid() || changelog_info_future_.valid()) {
      ImGui::Text("Checking for updates...");
      ImGui::Spacing();
    }

    if (checked_for_updates_ && update_check_result_.update_available &&
        !update_available_future_.valid() && !changelog_info_future_.valid()) {
      const uint32_t lines = 15;
      float height = ImGui::GetTextLineHeight() * lines;

      if (!changelog_.empty()) {
        if (compare_status_ == COMPARE_STATE::AHEAD) {
          ImGui::Text("What's new:");
        } else if (compare_status_ == COMPARE_STATE::BEHIND) {
          ImGui::Text("Rolling back:");
        } else {
          ImGui::Text("Changelog:");
        }

        ImGui::Spacing();

        const ImVec2 muli_input_text_pos = ImGui::GetCursorScreenPos();

        ImGui::BeginChild("##ChangelogChild", ImVec2(-1, height),
                          ImGuiChildFlags_Borders);
        ImGui::TextWrapped("%s", changelog_.c_str());
        ImGui::EndChild();
        const ImVec2 item_size = ImGui::GetItemRectSize();
        const ImVec2 end_pos = ImVec2(muli_input_text_pos.x + item_size.x,
                                      muli_input_text_pos.y + item_size.y);

        ImDrawList* draw_list = ImGui::GetWindowDrawList();

        draw_list->AddRect(muli_input_text_pos, end_pos,
                           IM_COL32(50, 96, 168, 200), 0.0f, 3.0f);
      }

      {
        if (!changelog_.empty()) {
          ImGui::Spacing();
        }

        ImGui::TextLinkOpenURL(
            fmt::format("Release {} details", update_check_result_.metadata.tag)
                .c_str(),
            "https://github.com/Davuksl/xenia-canary/releases/latest");

        ImGui::Spacing();
      }

      if (!update_check_result_.metadata.commit_date.empty()) {
        const std::string build_date = fmt::format(
            "Build Date: {}", update_check_result_.metadata.commit_date);
        ImGui::TextUnformatted(build_date.c_str());
      }

      ImGui::Spacing();

      if (download_future_.valid()) {
        ImGui::Separator();

        ImGui::ProgressBar(download_progress_, ImVec2(-1.0f, 0.0f));
        ImGui::Spacing();

        std::string downloading_lbl = "Downloading...";

        ImVec2 dl_lbl_size = ImGui::CalcTextSize(downloading_lbl.c_str());
        ImVec2 dl_btn_size = ImVec2(dl_lbl_size.x + btn_width_padding,
                                    dl_lbl_size.y + btn_height_padding);

        ImGui::SetCursorPosX((ImGui::GetWindowWidth() - dl_btn_size.x) * 0.5f);

        ImGui::BeginDisabled(true);
        ImGui::Button(downloading_lbl.c_str(), dl_btn_size);
        ImGui::EndDisabled();
      }

      if (downloaded_failed_) {
        ImGui::Separator();

        std::string dl_failed_desc = "Download failed try again!";
        std::string error_code = fmt::format(
            "Error Code: {}", static_cast<int32_t>(download_response_code_));

        ImGui::TextUnformatted(dl_failed_desc.c_str());
        ImGui::TextUnformatted(error_code.c_str());
      }

      if (!hide_download_button_) {
        ImGui::Separator();

        std::string dl_lbl =
            fmt::format("Download {}", update_check_result_.metadata.tag);

        ImVec2 dl_lbl_size = ImGui::CalcTextSize(dl_lbl.c_str());
        ImVec2 dl_btn_size = ImVec2(dl_lbl_size.x + btn_width_padding,
                                    dl_lbl_size.y + btn_height_padding);

        ImGui::SetCursorPosX((ImGui::GetWindowWidth() - dl_btn_size.x) * 0.5f);

        if (ImGui::Button(dl_lbl.c_str(), dl_btn_size)) {
          downloaded_file_path_ =
              xe::filesystem::GetExecutableFolder() / artifact_name_;

          std::error_code file_error;
          const bool file_exists =
              std::filesystem::exists(downloaded_file_path_, file_error);

          if (file_error) {
            XELOGE("Failed to check for existing update file {}: {}",
                   downloaded_file_path_.string(), file_error.message());
            downloaded_file_path_.clear();
            download_startup_pending = false;
          } else if (file_exists && !replace_file_) {
            show_replace_dialog_ = true;
            ImGui::OpenPopup("Replace");
          }

          if (!file_error) {
            download_startup_pending = true;
          }
        }
      }

      if (download_startup_pending && !downloaded_ &&
          !download_future_.valid() && !show_replace_dialog_ &&
          !downloaded_file_path_.empty()) {
        std::error_code file_error;
        const bool exists =
            std::filesystem::exists(downloaded_file_path_, file_error);

        if (file_error) {
          XELOGE("Failed to check for existing update file {}: {}",
                 downloaded_file_path_.string(), file_error.message());
          downloaded_failed_ = true;
          hide_download_button_ = false;
          downloaded_file_path_.clear();
        } else if (!exists || replace_file_) {
          auto callback = [this](double now, double total) {
            if (total > 0.0) {
              download_progress_ = static_cast<float>(now / total);
            }
          };

          download_future_ = updater_->DownloadLatestReleaseAsync(
              artifact_name_, downloaded_file_path_.string(), cancel_request,
              callback);

          hide_download_button_ = true;
          downloaded_ = false;
          downloaded_failed_ = false;
        } else {
          replace_file_ = false;
        }

        download_startup_pending = false;
      }

      if (download_future_.valid()) {
        if (download_future_.wait_for(0ms) == std::future_status::ready) {
          download_response_code_ = download_future_.get();

          if (download_response_code_ == HTTP_STATUS_CODE::HTTP_OK) {
            downloaded_ = true;
          } else {
            // If download failed show download button again to retry
            downloaded_ = false;
            downloaded_failed_ = true;
            hide_download_button_ = false;
            downloaded_file_path_.clear();
            download_progress_ = 0.0f;
            replace_file_ = false;
          }
        }
      }

      ImGui::SetNextWindowPos(center, ImGuiCond_Always, ImVec2(0.5f, 0.5f));
      ImGui::SetNextWindowSizeConstraints(ImVec2(300, -1), ImVec2(300, -1));
      if (ImGui::BeginPopupModal("Replace", &show_replace_dialog_,
                                 ImGuiWindowFlags_AlwaysAutoResize |
                                     ImGuiWindowFlags_NoMove |
                                     ImGuiWindowFlags_NoScrollbar)) {
        float btn_width = (ImGui::GetContentRegionAvail().x * 0.5f) -
                          (ImGui::GetStyle().ItemSpacing.x * 0.5f);

        const std::string desc =
            std::format("Replace existing {}?", artifact_name_);

        ImVec2 desc_size = ImGui::CalcTextSize(desc.c_str());

        ImGui::SetCursorPosX((ImGui::GetWindowWidth() - desc_size.x) * 0.5f);
        ImGui::TextUnformatted(desc.c_str());
        ImGui::Separator();

        std::string yes_lbl = "Yes";
        ImVec2 yes_lbl_size = ImGui::CalcTextSize(yes_lbl.c_str());
        ImVec2 yes_btn_size =
            ImVec2(btn_width, yes_lbl_size.y + btn_height_padding);

        if (ImGui::Button(yes_lbl.c_str(), yes_btn_size)) {
          replace_file_ = true;
          ImGui::CloseCurrentPopup();
        }

        ImGui::SameLine();

        std::string cancel_lbl = "Cancel";
        ImVec2 cancel_lbl_size = ImGui::CalcTextSize(cancel_lbl.c_str());
        ImVec2 cancel_btn_size =
            ImVec2(btn_width, cancel_lbl_size.y + btn_height_padding);

        if (ImGui::Button(cancel_lbl.c_str(), cancel_btn_size)) {
          downloaded_file_path_.clear();
          ImGui::CloseCurrentPopup();
        }

        ImGui::EndPopup();
      }

      if (downloaded_) {
        ImGui::Separator();

        std::string apply_lbl = "Apply Update and Restart";
        ImVec2 apply_lbl_size = ImGui::CalcTextSize(apply_lbl.c_str());
        ImVec2 apply_btn_size = ImVec2(apply_lbl_size.x + btn_width_padding,
                                       apply_lbl_size.y + btn_height_padding);

        ImGui::SetCursorPosX((ImGui::GetWindowWidth() - apply_btn_size.x) *
                             0.5f);

        if (ImGui::Button(apply_lbl.c_str(), apply_btn_size)) {
          bool try_update = false;

#ifdef XE_PLATFORM_WIN32
          try_update = updater_->IsAnotherInstanceRunning();
#endif

          if (try_update) {
            show_in_use_warning_dialog_ = true;
            ImGui::OpenPopup("Multiple Instances Detected");
          } else {
            applying_update_failed_ =
                !updater_->UpdateAndRestart(downloaded_file_path_);

            if (!applying_update_failed_) {
              XELOGI("Applying update...");
              exit(0);
            }
          }
        }

        if (show_in_use_warning_dialog_) {
          ImGuiViewport* viewport = ImGui::GetMainViewport();
          ImVec2 center = viewport->GetCenter();
          ImGui::SetNextWindowPos(center, ImGuiCond_Always, ImVec2(0.5f, 0.5f));
          ImGui::SetNextWindowSizeConstraints(ImVec2(300, 110),
                                              ImVec2(400, 300));
        }

        if (ImGui::BeginPopupModal(
                "Multiple Instances Detected", &show_in_use_warning_dialog_,
                ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoMove |
                    ImGuiWindowFlags_NoScrollbar)) {
          float btn_width = (ImGui::GetContentRegionAvail().x * 0.5f) -
                            (ImGui::GetStyle().ItemSpacing.x * 0.5f);

          ImGui::Text("Multiple instances of Xenia Canary are running.");
          ImGui::Spacing();
          ImGui::TextWrapped(
              "Please close all other instances before applying the update.");
          ImGui::Spacing();

          std::string ok_lbl = "OK";

          ImVec2 ok_lbl_size = ImGui::CalcTextSize(ok_lbl.c_str());
          ImVec2 ok_btn_size =
              ImVec2(btn_width, ok_lbl_size.y + btn_height_padding);

          ImGui::SetCursorPosX((ImGui::GetWindowWidth() - ok_btn_size.x) *
                               0.5f);

          if (ImGui::Button(ok_lbl.c_str(), ok_btn_size)) {
            ImGui::CloseCurrentPopup();
            show_in_use_warning_dialog_ = false;
          }

          ImGui::EndPopup();
        }

        if (ImGui::IsItemHovered()) {
          ImGui::SetTooltip("Xenia will restart and apply the update.");
        }

        if (applying_update_failed_) {
          ImGui::Spacing();

          ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(240, 50, 50, 255));
          ImGui::TextUnformatted("Failed to apply update. Please try again.");
          ImGui::PopStyleColor();

          ImGui::Spacing();
        }
      }
    } else if (checked_for_updates_ && !update_check_result_.update_available) {
      switch (update_check_result_.metadata.response_code) {
        case HTTP_STATUS_CODE::HTTP_OK: {
          ImGui::Spacing();
          ImGui::Text("Up to date (%s)", update_check_result_.metadata.tag.c_str());
          ImGui::Spacing();

          ImGui::Spacing();
          ImGui::Text("Build Details:");
          const std::string branch = fmt::format("Branch: {}", XE_BUILD_BRANCH);
          const std::string date = fmt::format("Date: {}", XE_BUILD_DATE);
          const std::string commit =
              fmt::format("Commit: {}", XE_BUILD_COMMIT_SHORT);
          ImGui::TextWrapped("%s", branch.c_str());
          ImGui::TextUnformatted(date.c_str());
          ImGui::TextUnformatted(commit.c_str());

          ImGui::Spacing();
        } break;
        case HTTP_STATUS_CODE::HTTP_FORBIDDEN: {
          ImGui::Spacing();
          ImGui::Text("Failed to check for updates!");
          ImGui::TextWrapped(
              "You're rate limited from GitHub, try again later.");
          ImGui::Spacing();
        } break;
        case HTTP_STATUS_CODE::HTTP_NOT_FOUND: {
          ImGui::Spacing();
          ImGui::Text("Failed to check for updates!");
          ImGui::TextWrapped("Release or comparison unavailable.");
          ImGui::TextLinkOpenURL("View releases",
              "https://github.com/Davuksl/xenia-canary/releases");
          ImGui::Spacing();
        } break;
        case static_cast<uint32_t>(-1): {
          ImGui::Spacing();
          ImGui::Text("Failed to check for updates!");
          ImGui::Text("Try Again!");
          ImGui::Spacing();
        } break;
        default: {
          std::string error_code =
              fmt::format("Error Code: {}",
                          static_cast<int32_t>(
                              update_check_result_.metadata.response_code));

          ImGui::Spacing();
          ImGui::Text("Failed to check for updates!");
          ImGui::TextUnformatted(error_code.c_str());
          ImGui::Spacing();
        } break;
      }
    }

    ImGui::PopFont();

    ImGui::EndPopup();
  }
#endif  //  DEBUG

  if (!updater_opened_) {
    Close();
    ImGui::CloseCurrentPopup();
    emulator_window_->ToggleUpdaterDialog();
  }
}

bool UpdaterCompletionDialog::CopyFilePathToClipboard(
    const std::wstring& file_path) {
  std::u16string file_to_copy_path(file_path.begin(), file_path.end());

#ifdef XE_PLATFORM_WIN32
  size_t path_size =
      string_util::size_in_bytes(file_to_copy_path.c_str(), true);
  size_t buffer_size = path_size + sizeof(DROPFILES) + sizeof(char16_t);

  HGLOBAL dropped_files_data_ptr = GlobalAlloc(GHND, buffer_size);

  if (!dropped_files_data_ptr) {
    return false;
  }

  DROPFILES* drop_files_ptr =
      reinterpret_cast<DROPFILES*>(GlobalLock(dropped_files_data_ptr));

  if (!drop_files_ptr) {
    GlobalFree(dropped_files_data_ptr);
    return false;
  }

  drop_files_ptr->pFiles = sizeof(DROPFILES);
  drop_files_ptr->fWide = TRUE;

  char16_t* files_ptr = reinterpret_cast<char16_t*>(drop_files_ptr + 1);
  memcpy(files_ptr, file_to_copy_path.c_str(), path_size);
  GlobalUnlock(dropped_files_data_ptr);

  bool copied = false;

  if (OpenClipboard(nullptr)) {
    if (EmptyClipboard()) {
      copied = SetClipboardData(CF_HDROP, dropped_files_data_ptr) != nullptr;
    }

    CloseClipboard();
  }

  if (!copied) {
    GlobalFree(dropped_files_data_ptr);
  }

  return copied;
#else
  return false;
#endif
}

void UpdaterCompletionDialog::OnDraw(ImGuiIO& io) {
  if (!updater_completion_opened_) {
    updater_completion_opened_ = true;
    ImGui::OpenPopup("Update Failed");
  }

  ImGuiViewport* viewport = ImGui::GetMainViewport();
  ImVec2 center = viewport->GetCenter();

  float btn_height_padding = ImGui::GetStyle().FramePadding.x * 4.0f;

  ImGui::SetNextWindowPos(center, ImGuiCond_Always, ImVec2(0.5f, 0.5f));
  if (ImGui::BeginPopupModal(
          "Update Failed", &updater_completion_opened_,
          ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoMove)) {
    float btn_width = (ImGui::GetContentRegionAvail().x * 0.5f) -
                      (ImGui::GetStyle().ItemSpacing.x * 0.5f);

    ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase * 1.05f);

    if (!updated_) {
      const std::string desc = "Automatic update failed.";
      ImVec2 desc_size = ImGui::CalcTextSize(desc.c_str());

      ImGui::SetCursorPosX((ImGui::GetWindowWidth() - desc_size.x) * 0.5f);

      ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(240, 50, 50, 255));
      ImGui::TextUnformatted(desc.c_str());
      ImGui::PopStyleColor();

      ImGui::Separator();

      ImGui::Spacing();
      ImGui::Spacing();

      std::string update_lbl = "Try updating again?";

      ImVec2 update_lbl_size = ImGui::CalcTextSize(update_lbl.c_str());
      ImVec2 update_btn_size =
          ImVec2(btn_width, update_lbl_size.y + btn_height_padding);

      ImGui::SetCursorPosX((ImGui::GetWindowWidth() - update_btn_size.x) *
                           0.5f);
      if (ImGui::Button(update_lbl.c_str(), update_btn_size)) {
        updater_completion_opened_ = false;
        emulator_window_->ToggleUpdaterDialog();
      }

      ImGui::Spacing();
      ImGui::Spacing();

      std::string update_log_lbl = "View update log";

      ImVec2 update_log_lbl_size = ImGui::CalcTextSize(update_log_lbl.c_str());
      ImVec2 update_log_btn_size =
          ImVec2(btn_width, update_log_lbl_size.y + btn_height_padding);

      ImGui::SetCursorPosX((ImGui::GetWindowWidth() - update_log_btn_size.x) *
                           0.5f);
      if (ImGui::Button(update_log_lbl.c_str(), update_log_btn_size)) {
        show_update_log_ = true;
        ImGui::OpenPopup("Update Log");
      }

      // The larger font causes vertical scroll bar to show so we use
      // ImGuiWindowFlags_NoScrollbar

      ImGui::SetNextWindowPos(center, ImGuiCond_Always, ImVec2(0.5f, 0.5f));
      ImGui::SetNextWindowSizeConstraints(ImVec2(550, -1), ImVec2(550, -1));
      if (ImGui::BeginPopupModal("Update Log", &show_update_log_,
                                 ImGuiWindowFlags_AlwaysAutoResize |
                                     ImGuiWindowFlags_NoMove |
                                     ImGuiWindowFlags_NoScrollbar)) {
        const uint32_t lines = 20;
        float height = ImGui::GetTextLineHeight() * lines;

        const auto update_log_path =
            xe::filesystem::GetExecutableFolder() / update_log_filename_;

        std::stringstream buffer;
        std::error_code ec;

        if (std::filesystem::exists(update_log_path, ec) && !ec) {
          std::ifstream log(update_log_path);

          buffer << log.rdbuf();
          log.close();
        } else {
          const std::string missing_log =
              fmt::format("{} not found.", update_log_filename_);
          ImGui::TextUnformatted(missing_log.c_str());
          ImGui::Separator();
          ImGui::Spacing();
        }

        const ImVec2 muli_input_text_pos = ImGui::GetCursorScreenPos();

        ImGui::BeginChild("##UpdatelogChild", ImVec2(-1, height),
                          ImGuiChildFlags_Borders);
        const std::string log_text = buffer.str();
        ImGui::TextWrapped("%s", log_text.c_str());
        ImGui::EndChild();
        const ImVec2 item_size = ImGui::GetItemRectSize();
        const ImVec2 end_pos = ImVec2(muli_input_text_pos.x + item_size.x,
                                      muli_input_text_pos.y + item_size.y);

        ImDrawList* draw_list = ImGui::GetWindowDrawList();

        draw_list->AddRect(muli_input_text_pos, end_pos,
                           IM_COL32(50, 96, 168, 200), 0.0f, 3.0f);

        std::string copy_btn = "";

#ifdef XE_PLATFORM_WIN32
        copy_btn = "Copy Log File";
#else
        copy_btn = "Copy Log Text";
#endif

        ImVec2 copy_log_lbl_size = ImGui::CalcTextSize(copy_btn.c_str());
        ImVec2 copy_log_btn_size =
            ImVec2(-1, copy_log_lbl_size.y + btn_height_padding);

        if (ImGui::Button(copy_btn.c_str(), copy_log_btn_size)) {
#ifdef XE_PLATFORM_WIN32
          bool copy_success =
              CopyFilePathToClipboard(update_log_path.wstring());

          if (!copy_success) {
            XELOGE(
                "Failed to copy file to clipboard. Copying the text instead.");
            ImGui::SetClipboardText(buffer.str().c_str());
          }
#else
          ImGui::SetClipboardText(buffer.str().c_str());
#endif
        }

        ImGui::EndPopup();
      }

      ImGui::Spacing();
      ImGui::Spacing();

      ImGui::Separator();

      ImGui::Text("To update Xenia Canary manually:");
      const std::string extract_instruction =
          fmt::format("1. Extract the zip file: {}", artifact_name_);
      ImGui::TextUnformatted(extract_instruction.c_str());
      ImGui::Text("2. Replace the current Xenia executable with the new one.");
      ImGui::Text("3. Delete the zip file.");
    }

    ImGui::PopFont();

    ImGui::EndPopup();
  }

  if (!updater_completion_opened_) {
    Close();
    ImGui::CloseCurrentPopup();
    emulator_window_->ToggleCompletionDialog();
  }
}

}  // namespace app
}  // namespace xe
