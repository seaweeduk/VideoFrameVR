// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <string>

class AppLock;
class CommandInbox;
struct GLFWwindow;
class RunningVideo;

// Text from the desktop clipboard, on one line.
std::string clipboardText(GLFWwindow* window);

// The desktop window's keys, from GLFW's callbacks (on the GL thread, inside
// glfwPollEvents): what a command does, they post; flip changes at once
// unless the app is locked; held keys and typed text wait for the frame loop.
struct KeyboardInput {
  CommandInbox& inbox;
  RunningVideo& running;
  const AppLock& lock;
  bool seekBackKey = false;     // arrow keys held down
  bool seekForwardKey = false;
  bool turnLeftKey = false;     // A / D held down
  bool turnRightKey = false;
  // While the menu's search field is open, the keyboard types into it.
  bool textInput = false;
  std::string typed;
  int backspaces = 0;
  int cursorSteps = 0;  // ← → (Home and End: far enough to the start or the end)
  bool submit = false;
  bool stopTyping = false;  // Esc while typing: leave the search keyboard
  double lastEscape = -10;  // glfwGetTime() of the last Esc; a second one soon after quits

  void onKey(GLFWwindow* window, int key, int action, int mods);
  void onChar(unsigned int codepoint);
};
