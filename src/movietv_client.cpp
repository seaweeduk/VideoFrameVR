// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "movietv_client.h"
#include "emby_client.h"
#include "file_util.h"
#include "jellyfin_client.h"
#include "plex_client.h"

#include <set>
#include <string_view>

void MovieTvTrack::setName(const std::string& label, const std::string& spoken) {
  if (!label.empty() && label.find(title) != label.npos) name = label;
  else if (label.empty() || (!spoken.empty() && lowerCase(title).find(lowerCase(spoken)) != title.npos)) name = title;
  else name = label + " · " + title;
}

bool MovieTvTitle::validPlayItems() const {
  if (playItems.empty()) return true;
  if (item.id.empty() || playItems.size() != versions.size()) return false;
  std::set<std::string_view> ids, items;
  for (const auto& v : versions) {
    if (v.id.empty() || !ids.insert(v.id).second) return false;
    const auto it = playItems.find(v.id);
    if (it == playItems.end() || it->second.type != item.type || it->second.id.empty() ||
        !items.insert(it->second.id).second) return false;
  }
  return true;
}

const MovieTvVersion* MovieTvTitle::version(const std::string& id) const {
  if (!validPlayItems()) return nullptr;
  for (const auto& v : versions) {
    if (!id.empty() && id != v.id) continue;
    if (!id.empty() || playItems.empty()) return &v;
    const auto it = playItems.find(v.id);
    if (it != playItems.end() && it->second.id == item.id) return &v;
  }
  return id.empty() && !versions.empty() ? &versions.front() : nullptr;
}

const MovieTvItem* MovieTvTitle::playItem(const MovieTvVersion& selected) const {
  if (selected.id.empty() || !version(selected.id)) return nullptr;
  if (playItems.empty()) return &item;
  const auto it = playItems.find(selected.id);
  return it == playItems.end() ? nullptr : &it->second;
}

MovieTvResult<MovieTvClient::Candidates> MovieTvClient::signIn(
    const MovieTvLogin&, const std::string&, ShowCode, MovieTvBrowse::Cancel) const {
  return MovieTvError{MovieTvError::Reason::InvalidAddress};
}

MovieTvResult<std::vector<MovieTvClient::Found>> MovieTvClient::discover(MovieTvBrowse::Cancel) const {
  return MovieTvError{MovieTvError::Reason::NoServers};
}

MovieTvResult<MovieTvClient::Checked> MovieTvClient::inspect(
    const Found&, const std::string&, MovieTvBrowse::Cancel) const {
  return MovieTvError{MovieTvError::Reason::InvalidAddress};
}

MovieTvResult<MovieTvClient::Candidates> MovieTvClient::signInAt(
    Checked, const MovieTvLogin::Credentials&, ShowCode, MovieTvBrowse::Cancel) const {
  return MovieTvError{MovieTvError::Reason::InvalidAddress};
}

bool movieTvPermits(const MovieTvAbilities& abilities, MovieTvMode mode, MovieTvRoute route) {
  switch (route) {
    case MovieTvRoute::Lan: return true;
    case MovieTvRoute::Remote:
      return !abilities.connectionModes || mode == MovieTvMode::Direct || mode == MovieTvMode::Relay;
    case MovieTvRoute::Relay:
      return abilities.connectionModes && abilities.relayKbps > 0 && mode == MovieTvMode::Relay;
  }
  return false;
}

std::string withoutWebClient(std::string address) {
  address = address.substr(0, address.find_first_of("?#"));
  const auto scheme = address.find("://");
  const auto path = address.find('/', scheme == address.npos ? 0 : scheme + 3);
  if (path == address.npos) return address;
  return address.substr(0, (address + "/").find("/web/", path));
}

const std::vector<const MovieTvClient*>& movieTvClients() {
  static const std::vector<const MovieTvClient*> clients{&plexClient(), &jellyfinClient(), &embyClient()};
  return clients;
}

const MovieTvClient* movieTvClient(const std::string& service) {
  for (const auto* client : movieTvClients())
    if (client->service().id == service) return client;
  return nullptr;
}
