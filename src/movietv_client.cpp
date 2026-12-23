#include "movietv_client.h"
#include "plex_client.h"

MovieTvResult<std::vector<MovieTvClient::Found>> MovieTvClient::discover(MovieTvBrowse::Cancel) const {
  return MovieTvError{MovieTvError::Reason::NoServers};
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

const std::vector<const MovieTvClient*>& movieTvClients() {
  static const std::vector<const MovieTvClient*> clients{&plexClient()};
  return clients;
}

const MovieTvClient* movieTvClient(const std::string& service) {
  for (const auto* client : movieTvClients())
    if (client->service().id == service) return client;
  return nullptr;
}
