#pragma once

#include "movietv.h"

#include <optional>

struct StreamOutput;
struct StreamQuality;

// Only the draft is local. Link codes, choices and connection states come
// from the owner, including when sign-in started outside the menu.
struct MovieTvSettings {
  std::string service;
  size_t choice = 0, saved = 0;
  std::string choiceId;
  MovieTvMode mode = MovieTvMode::Local;
  std::optional<std::string> forget, shownAdded;

  const MovieTvView::Server* selectSaved(const MovieTvView& view, const std::string& id) {
    for (size_t i = 0; i < view.servers.size(); ++i) {
      if (view.servers[i].id != id) continue;
      saved = i;
      return &view.servers[i];
    }
    return nullptr;
  }

  struct Form {
    enum Step { Address, Token, Submitted, Finding, Rename } step = Address;
    MovieTvLogin login;
    std::string server, alias;
    size_t first = 0;
    MovieTvMode mode = MovieTvMode::Local;
    const std::string& field() const {
      if (step == Rename) return alias;
      return step == Token ? login.token : login.address;
    }
  } form;
};

std::string movieTvServiceNames(const MovieTvView& view);
std::string movieTvServerName(const MovieTvView& view, const MovieTvView::Server& server);
std::string movieTvConnectionText(const MovieTvView::Connection& connection);
std::string movieTvErrorText(const MovieTvError& error);
std::string streamPictureText(const StreamOutput& output);
std::string streamOutputText(const StreamOutput& output);
std::string streamQualityText(StreamQuality quality);
