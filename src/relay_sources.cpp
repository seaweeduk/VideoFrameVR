#include "relay_sources.h"

#include "deovr_json.h"

#include <unistd.h>

#include <algorithm>
#include <filesystem>

namespace relay {
namespace {

using nlohmann::json;
using Page = SourcesPage;
using Action = Page::Action;
using Operation = Page::Operation;
using namespace std::chrono_literals;

bool number(const json& j, const char* key) {
  return j.contains(key) && j[key].is_number_unsigned();
}

bool readAction(const json& row, Action& a) {
  a.id = deovr::text(row, "id");
  a.label = deovr::text(row, "label");
  if (a.id.empty() || a.label.empty()) return false;
  if (!row.contains("input")) return true;
  const auto& input = row["input"];
  if (!number(input, "max_bytes") || input["max_bytes"] == 0 || input["max_bytes"] > 2048) return false;
  a.maxBytes = input["max_bytes"];
  const auto kind = deovr::text(input, "kind");
  if (kind == "text") {
    a.input = Action::Input::Text;
    a.hint = deovr::text(input, "hint");
    return true;
  }
  if (kind != "file" || !input.contains("extensions") || !input["extensions"].is_array()) return false;
  a.input = Action::Input::File;
  for (const auto& suffix : input["extensions"]) {
    if (!suffix.is_string() || suffix.get<std::string>().empty()) return false;
    a.extensions.push_back("." + deovr::lower(suffix));
  }
  return !a.extensions.empty();
}

bool readPage(const json& v, Page& p) {
  p.title = deovr::text(v, "title");
  p.instructions = deovr::text(v, "instructions");
  if (p.title.empty() || !number(v, "page") || !number(v, "pages") ||
      !v.contains("actions") || !v["actions"].is_array() || v["actions"].size() > 14 ||
      !v.contains("prompt") || !v.contains("operation")) return false;
  p.page = v["page"];
  p.pages = v["pages"];
  if (!p.page || p.page > p.pages) return false;
  for (const auto& row : v["actions"]) {
    Action a;
    if (!readAction(row, a)) return false;
    for (const auto& prev : p.actions)
      if (prev.id == a.id) return false;
    p.actions.push_back(std::move(a));
  }
  if (const auto& prompt = v["prompt"]; !prompt.is_null()) {
    if (!number(prompt, "until")) return false;
    p.prompt = Page::Prompt{deovr::text(prompt, "address"), deovr::text(prompt, "code"), prompt["until"]};
    if (p.prompt->code.empty() || p.prompt->address.empty()) return false;
  }
  if (const auto& op = v["operation"]; !op.is_null()) {
    if (!number(op, "request") || !number(op, "job")) return false;
    const auto state = deovr::text(op, "state");
    using S = Operation::State;
    if (state != "working" && state != "done" && state != "failed") return false;
    p.operation = Operation{op["request"], op["job"], state == "working" ? S::Working :
                            state == "done" ? S::Done : S::Failed, deovr::text(op, "message")};
  }
  return true;
}

bool valid(const Action& action, const std::string& value) {
  if (action.input == Action::Input::None) return value.empty();
  if (value.size() > action.maxBytes || value.find('\0') != std::string::npos ||
      value.find_first_not_of(" \t\n\r\f\v") == std::string::npos) return false;
  if (action.input == Action::Input::Text) return true;
  const std::filesystem::path file(value);
  const auto& allowed = action.extensions;
  std::error_code ec;
  return file.is_absolute() &&
         std::find(allowed.begin(), allowed.end(), deovr::lower(file.extension())) != allowed.end() &&
         std::filesystem::is_regular_file(std::filesystem::symlink_status(file, ec));
}

}  // namespace

void RelaySources::reject() {
  auto page = std::make_shared<Page>(*page_);
  page->state = Page::State::Rejected;
  page_ = std::move(page);
}

bool RelaySources::send(int fd, State state, const json& command) {
  const json envelope{{"action", "setup"}, {"request", request_ + 1}, {"command", command}};
  std::string line;
  try {
    line = envelope.dump() + '\n';
  } catch (const json::type_error&) {
    // A local name that isn't UTF-8 mustn't be replaced with another path.
  }
  if (line.empty() || line.size() > 4096) {
    if (state != State::Submitting) return false;
    reject();
    return true;
  }
  if (write(fd, line.data(), line.size()) != static_cast<ssize_t>(line.size())) return false;
  ++request_;
  state_ = state;
  deadline_ = Clock::now() + 3s;
  page_.reset();
  return true;
}

bool RelaySources::update(int fd, const Visit& visit, bool locked,
                          std::optional<SourcesVisit::Submission> submission) {
  if (state_ == State::Unsupported) return true;
  if (Clock::now() >= deadline_) {
    if (state_ != State::Opening) return false;
    // Older children ignore setup. Close a late open but keep playback.
    if (!send(fd, State::Unsupported, {{"op", "close"}})) return false;
    deadline_ = Clock::time_point::max();
    visit_.reset();
    auto page = std::make_shared<Page>();
    page->state = Page::State::UpdateNeeded;
    page_ = std::move(page);
    return true;
  }
  if (state_ == State::Closed && visit) {
    visit_ = visit;
    json open{{"op", "open"}};
    if (!visit->item.empty()) open["item"] = visit->item;
    return send(fd, State::Opening, open);
  }
  if (state_ != State::Showing) return true;
  if (visit_ != visit) return send(fd, State::Closing, {{"op", locked ? "lock" : "close"}});
  if (!submission) return true;
  if (submission->page != page_ || submission->index >= page_->actions.size()) {
    reject();
    return true;
  }
  const auto& a = page_->actions[submission->index];
  if (!valid(a, submission->value)) {
    reject();
    return true;
  }
  json submit{{"op", "submit"}, {"revision", page_->revision}, {"id", a.id}};
  if (a.input != Action::Input::None) submit["value"] = submission->value;
  return send(fd, State::Submitting, submit);
}

SourcesView RelaySources::view(const Visit& visit) const {
  return state_ == State::Unsupported || visit == visit_ ? page_ : nullptr;
}

bool RelaySources::event(const json& j) {
  if (!number(j, "request") || j["request"] != request_ || state_ == State::Closed ||
      state_ == State::Unsupported) return true;
  if (!number(j, "revision") || !j.contains("accepted") || !j["accepted"].is_boolean() ||
      !j.contains("keep_alive") || !j["keep_alive"].is_boolean() || !j.contains("view")) return false;
  const uint64_t revision = j["revision"];
  if (revision < revision_ || (revision == revision_ && state_ == State::Showing)) return true;
  if (state_ == State::Closing || state_ == State::Finishing) {
    if (!j["view"].is_null() || !j["accepted"].get<bool>()) return false;
    state_ = j["keep_alive"].get<bool>() ? State::Finishing : State::Closed;
    visit_.reset();
    job_.reset();
  } else {
    auto page = std::make_shared<Page>();
    if (!j["keep_alive"].get<bool>() || !readPage(j["view"], *page)) return false;
    const bool accepted = j["accepted"];
    if (const auto& op = page->operation) {
      // A cancellation can start a new job. An update to an existing
      // one must still name both the request and the job that started it.
      const bool started = state_ == State::Submitting && accepted && op->request == request_;
      if (!started && (!job_ || job_->request != op->request || job_->job != op->job)) return true;
    }
    job_ = page->operation;
    page->revision = revision;
    page->state = accepted ? Page::State::Available : Page::State::Rejected;
    page_ = std::move(page);
    state_ = State::Showing;
  }
  revision_ = revision;
  deadline_ = Clock::time_point::max();
  return true;
}

}  // namespace relay
