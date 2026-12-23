// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "keyboard_input.h"

#include "app_lock.h"
#include "command_inbox.h"
#include "menu_command.h"
#include "running_video.h"
#include "video_format.h"

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include <algorithm>
#include <cstdio>
#include <string>

namespace {

std::string utf8(unsigned int codepoint) {
  std::string s;
  if (codepoint < 0x80) {
    s += static_cast<char>(codepoint);
  } else if (codepoint < 0x800) {
    s += static_cast<char>(0xC0 | (codepoint >> 6));
    s += static_cast<char>(0x80 | (codepoint & 0x3F));
  } else if (codepoint < 0x10000) {
    s += static_cast<char>(0xE0 | (codepoint >> 12));
    s += static_cast<char>(0x80 | ((codepoint >> 6) & 0x3F));
    s += static_cast<char>(0x80 | (codepoint & 0x3F));
  } else {
    s += static_cast<char>(0xF0 | (codepoint >> 18));
    s += static_cast<char>(0x80 | ((codepoint >> 12) & 0x3F));
    s += static_cast<char>(0x80 | ((codepoint >> 6) & 0x3F));
    s += static_cast<char>(0x80 | (codepoint & 0x3F));
  }
  return s;
}

}  // namespace

std::string clipboardText(GLFWwindow* window) {
  const char* clip = glfwGetClipboardString(window);
  std::string text = clip ? clip : "";
  std::replace(text.begin(), text.end(), '\n', ' ');
  std::replace(text.begin(), text.end(), '\r', ' ');
  return text;
}

void KeyboardInput::onKey(GLFWwindow* window, int key, int action, int mods) {
  if (textInput) {
    // Letters arrive through onChar; only editing keys matter here.
    if (action == GLFW_RELEASE) return;
    if (key == GLFW_KEY_V && (mods & GLFW_MOD_CONTROL)) typed += clipboardText(window);
    else if (key == GLFW_KEY_BACKSPACE) ++backspaces;
    else if (key == GLFW_KEY_LEFT || key == GLFW_KEY_RIGHT) cursorSteps += key == GLFW_KEY_LEFT ? -1 : 1;
    else if (key == GLFW_KEY_HOME || key == GLFW_KEY_END) cursorSteps = key == GLFW_KEY_HOME ? -(1 << 20) : 1 << 20;
    else if (key == GLFW_KEY_ENTER || key == GLFW_KEY_KP_ENTER) submit = true;
    else if (key == GLFW_KEY_ESCAPE && action == GLFW_PRESS) stopTyping = true;
    else if (key == GLFW_KEY_TAB && action == GLFW_PRESS) inbox.post({MenuCommand::ToggleMenu});
    return;
  }
  // Seeking repeats on its own while the key is held, so track press/release.
  if (key == GLFW_KEY_LEFT || key == GLFW_KEY_RIGHT) {
    const bool down = action != GLFW_RELEASE;
    (key == GLFW_KEY_LEFT ? seekBackKey : seekForwardKey) = down;
    return;
  }
  if (key == GLFW_KEY_A || key == GLFW_KEY_D) {
    const bool down = action != GLFW_RELEASE;
    (key == GLFW_KEY_A ? turnLeftKey : turnRightKey) = down;
    return;
  }
  if (action != GLFW_PRESS) return;

  switch (key) {
    case GLFW_KEY_ESCAPE: {
      // Quitting takes two presses, so a stray Esc doesn't end the video.
      const double now = glfwGetTime();
      if (now - lastEscape < 1.5) {
        inbox.post({MenuCommand::Quit});
      } else {
        lastEscape = now;
        std::printf("Press Esc again to quit\n");
      }
      break;
    }
    case GLFW_KEY_TAB: inbox.post({MenuCommand::ToggleMenu}); break;
    case GLFW_KEY_SPACE: inbox.post({MenuCommand::TogglePause}); break;
    case GLFW_KEY_UP: inbox.post({MenuCommand::NextVideo}); break;
    case GLFW_KEY_DOWN: inbox.post({MenuCommand::PreviousVideo}); break;
    case GLFW_KEY_M: inbox.post({MenuCommand::ToggleMute}); break;
    case GLFW_KEY_P:
      inbox.post({MenuCommand::SetProjection,
                  static_cast<double>(nextProjection(running.format.projection))});
      break;
    case GLFW_KEY_L:
      inbox.post({MenuCommand::SetStereo, static_cast<double>(nextStereo(running.format.stereo))});
      break;
    case GLFW_KEY_T: inbox.post({MenuCommand::TogglePassthrough}); break;
    case GLFW_KEY_R: inbox.post({MenuCommand::Recenter, 1}); break;
    case GLFW_KEY_C:
      inbox.post({MenuCommand::SetScreenCurve,
                  running.screen.size.curve > 0 ? 0.0 : ScreenSize::kMaxCurve * 100.0});
      break;
    case GLFW_KEY_F:
      if (lock.locked()) return;
      running.flipVideo = !running.flipVideo;
      std::printf("Video flip: %s\n", running.flipVideo ? "on" : "off");
      break;
    case GLFW_KEY_W:
    case GLFW_KEY_S:
      inbox.post({MenuCommand::SetScreenDistance, running.screen.size.distance * 100.0 +
                                                      (key == GLFW_KEY_W ? -25 : 25)});
      break;
    case GLFW_KEY_Q:
    case GLFW_KEY_E:
      inbox.post({MenuCommand::SetScreenHeight, running.screen.size.height * 100.0 *
                                                    (key == GLFW_KEY_Q ? 1 / 1.1 : 1.1)});
      break;
    default: break;
  }
}

// + and - by the typed character, so they work on any keyboard layout and
// on the number pad. Held keys repeat through the system's key repeat.
void KeyboardInput::onChar(unsigned int codepoint) {
  if (textInput) {
    typed += utf8(codepoint);
    return;
  }
  if (codepoint == '+' || codepoint == '-')
    inbox.post({MenuCommand::StepVolume, codepoint == '+' ? 1.0 : -1.0});
}
