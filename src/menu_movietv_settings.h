#pragma once

#include "movietv.h"

#include <optional>

struct StreamOutput;
struct StreamQuality;

struct MovieTvSettings {
  static std::string named(const char* format, const std::string& name);
  static const char* modeName(MovieTvMode mode);
  std::string service;
  std::optional<std::string> shownAdded;
  struct List {};
  struct Manage {
    std::string id;
    bool confirming = false;
  };
  struct Add {};
  std::variant<List, Manage, Add> panel;
  static constexpr size_t kPerPage = 4;
  size_t page = 0;

  void showList(size_t next) {
    page = next;
    panel = List{};
  }
  void addServer() { panel = Add{}; }

  const MovieTvView::Server* selectSaved(const MovieTvView& view, const std::string& id) {
    for (size_t i = 0; i < view.servers.size(); ++i) {
      if (view.servers[i].id != id) continue;
      page = i / kPerPage;
      panel = Manage{view.servers[i].id};
      return &view.servers[i];
    }
    return nullptr;
  }

  struct Rule { double x, y, w; };
  struct Heading { double x, y, w; std::string text; };
  struct ServerRow {
    double x, y, w, textWidth;
    std::string service, name, detail;
    enum Status { Idle, Online, Busy, Failed, Picker } status;
    bool selected;
  };
  struct Shown {
    std::vector<Rule> rules;
    std::vector<Heading> headings;
    std::vector<ServerRow> rows;
    std::vector<double> dialogRows;
    double codeTop = 0;
  } shown;

  // Only the draft is local. Link codes, choices and connection states come
  // from the owner, including when sign-in started outside the menu. The
  // steps typed into show in Settings' own panel, the others in the dialog.
  struct Form {
    enum Step { Idle, External, Address, Token, Submitted, Finding, Checking, Method, Username, Password, SigningIn,
                QuickConnect, Linking, Choosing, Review, Rename };
    Step step = Idle;
    std::string address, username, secret;
    std::string server, alias;  // saved server ID for Rename or Relink
    std::string relink;  // local to this saved sign-in form, not the server ID
    MovieTvView::Nearby::Suggestion suggestion;  // the discovered server, separate from the typed address
    MovieTvView::Checked checked;
    std::string choice;  // Review: the offered server whose connections are shown
    size_t first = 0;
    MovieTvMode mode = MovieTvMode::Local;
    bool preferPassword = false;  // after leaving Quick Connect or retrying a password
    const std::string& field() const {
      if (step == Rename) return alias;
      if (step == Username) return username;
      if (step == Token || step == Password) return secret;
      return address;
    }
    bool discovered() const { return !suggestion.id.empty(); }
    bool matchesTypedHost(const std::string& host) const;
    bool canConnect() const { return address.find_first_not_of(' ') != std::string::npos; }
    bool canSignIn() const { return username.find_first_not_of(' ') != std::string::npos; }
    bool canLink() const { return canConnect() && secret.find_first_not_of(' ') != std::string::npos; }
    std::string masked() const;
  } form;
};

std::string movieTvServiceNames(const MovieTvView& view);
std::string movieTvServerName(const MovieTvView& view, const MovieTvView::Server& server);
std::string movieTvConnectionText(const MovieTvView::Connection& connection);
std::string movieTvErrorText(const MovieTvError& error);
std::string streamPictureText(const StreamOutput& output);
std::string streamOutputText(const StreamOutput& output);
std::string streamQualityText(StreamQuality quality);
