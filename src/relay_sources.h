// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <nlohmann/json_fwd.hpp>

#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace relay {

// One immutable page. A button belongs to this exact page, even when the
// next one reuses its index, id or (after a restart) revision.
struct SourcesPage {
  enum class State { Waiting, Available, Rejected };
  State state = State::Waiting;
  uint64_t revision = 0, page = 1, pages = 1;
  std::string title, instructions, source;
  struct Action {
    enum class Input { None, Text, File };
    Input input = Input::None;
    std::string id, label, hint, source, note;
    size_t maxBytes = 0;
    std::vector<std::string> extensions;
    std::string role, subject, button;
  };
  std::vector<Action> actions;
  struct Prompt {
    std::string address, code;
    uint64_t until;
  };
  std::optional<Prompt> prompt;
  struct Operation {
    uint64_t request, job;
    enum class State { Working, Done, Failed } state;
    std::string message;
  };
  std::optional<Operation> operation;
};

using SourcesView = std::shared_ptr<const SourcesPage>;

// Under Shared::mutex. Leaving drops the whole visit, including queued
// input. The worker keeps its own reference until the close is acknowledged.
struct SourcesVisit {
  std::string item;
  SourcesView view = std::make_shared<SourcesPage>();
  struct Submission {
    SourcesView page;
    size_t index;
    std::string value;
  };
  std::optional<Submission> submission;
};

// Worker only. Serializes the private requests for one launch. A closed
// page may still own a job, including when a different Relay is selected.
class RelaySources {
 public:
  using Clock = std::chrono::steady_clock;
  using Visit = std::shared_ptr<SourcesVisit>;
  bool update(int fd, const Visit& visit, bool locked, std::optional<SourcesVisit::Submission> submission);
  bool event(const nlohmann::json& reply);
  SourcesView view(const Visit& visit) const;
  bool inUse() const { return state_ != State::Closed; }
  Clock::time_point deadline() const { return deadline_; }

 private:
  enum class State { Closed, Opening, Showing, Submitting, Closing, Finishing };
  bool send(int fd, State state, const nlohmann::json& command);
  void reject();
  State state_ = State::Closed;
  Visit visit_;
  SourcesView page_;
  Clock::time_point deadline_ = Clock::time_point::max();
  uint64_t request_ = 0, revision_ = 0;
  std::optional<SourcesPage::Operation> job_;
};

}  // namespace relay
