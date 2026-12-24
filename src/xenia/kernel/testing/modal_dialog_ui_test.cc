/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/kernel/xam/ui/modal_dialog_ui.h"

#include <string>
#include <utility>
#include <vector>

#include "third_party/catch/include/catch.hpp"
#include "third_party/imgui/imgui.h"

namespace xe {
namespace kernel {
namespace xam {
namespace ui {
namespace test {

// Opens up the row of buttons that the message boxes share. Never created: a
// dialog needs a window to live in.
class ButtonRow : public XamModalDialog {
 public:
  using XamModalDialog::DrawButtons;
};

// Draws message boxes frame by frame without a window or a graphics card. The
// settings and the way a controller is read are those of ImGuiDrawer.
class MessageBoxScreen {
 public:
  MessageBoxScreen()
      : previous_context_(ImGui::GetCurrentContext()),
        context_(ImGui::CreateContext()) {
    ImGui::SetCurrentContext(context_);
    auto& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableGamepad;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
    io.DisplaySize = ImVec2(1280.0f, 720.0f);
    io.IniFilename = nullptr;
    io.Fonts->AddFontDefaultVector();
  }

  ~MessageBoxScreen() {
    for (ImTextureData* texture : ImGui::GetPlatformIO().Textures) {
      texture->SetStatus(ImTextureStatus_Destroyed);
    }
    ImGui::DestroyContext(context_);
    ImGui::SetCurrentContext(previous_context_);
  }

  void Open(std::vector<std::string> buttons, int default_button) {
    buttons_ = std::move(buttons);
    default_button_ = default_button;
    first_draw_ = true;
  }

  // Draws one frame and returns the button that was pressed in it, or -1. A
  // press closes the message box.
  int Draw(bool a_held) {
    auto& io = ImGui::GetIO();
    if (a_held) {
      io.BackendFlags |= ImGuiBackendFlags_HasGamepad;
      io.AddKeyEvent(ImGuiKey_GamepadFaceDown, true);
    } else {
      io.ClearInputKeys();
    }

    ImGui::NewFrame();
    if (first_draw_) {
      ImGui::OpenPopup("Message Box");
    }
    int pressed = -1;
    if (ImGui::BeginPopupModal("Message Box", nullptr,
                               ImGuiWindowFlags_AlwaysAutoResize |
                                   ImGuiWindowFlags_NoSavedSettings)) {
      pressed =
          ButtonRow::DrawButtons(buttons_, first_draw_ ? default_button_ : -1);
      if (pressed >= 0) {
        ImGui::CloseCurrentPopup();
      }
      ImGui::EndPopup();
    }
    first_draw_ = false;
    ImGui::Render();

    for (ImTextureData* texture : ImGui::GetPlatformIO().Textures) {
      if (texture->Status == ImTextureStatus_WantDestroy) {
        texture->SetStatus(ImTextureStatus_Destroyed);
      } else {
        texture->SetStatus(ImTextureStatus_OK);
      }
    }
    return pressed;
  }

  // Draws a number of frames with A held or not and returns the first button
  // that was pressed, or -1.
  int DrawFrames(int count, bool a_held) {
    for (int i = 0; i < count; ++i) {
      const int pressed = Draw(a_held);
      if (pressed >= 0) {
        return pressed;
      }
    }
    return -1;
  }

 private:
  ImGuiContext* previous_context_;
  ImGuiContext* context_;
  std::vector<std::string> buttons_;
  int default_button_ = 0;
  bool first_draw_ = false;
};

TEST_CASE("A alone presses the default button of a message box",
          "[xam][ui][dialog]") {
  MessageBoxScreen screen;

  screen.Open({"OK"}, 0);
  CHECK(screen.DrawFrames(30, false) == -1);
  CHECK(screen.DrawFrames(6, true) == 0);

  screen.Open({"Yes", "No"}, 1);
  CHECK(screen.DrawFrames(30, false) == -1);
  CHECK(screen.DrawFrames(6, true) == 1);
}

TEST_CASE("A held since before a message box opened doesn't press its button",
          "[xam][ui][dialog]") {
  MessageBoxScreen screen;

  // The press that made the title open the message box.
  screen.Open({"OK"}, 0);
  CHECK(screen.DrawFrames(60, true) == -1);
  CHECK(screen.DrawFrames(2, false) == -1);
  REQUIRE(screen.DrawFrames(6, true) == 0);

  // The press that closed one message box when the next one follows at once.
  screen.Open({"OK"}, 0);
  CHECK(screen.DrawFrames(60, true) == -1);
  CHECK(screen.DrawFrames(2, false) == -1);
  CHECK(screen.DrawFrames(6, true) == 0);
}

}  // namespace test
}  // namespace ui
}  // namespace xam
}  // namespace kernel
}  // namespace xe
