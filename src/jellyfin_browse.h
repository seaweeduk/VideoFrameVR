#pragma once

#include "movietv.h"
#include "server_json.h"

namespace jellyfin {

const MovieTvLibrary* library(const MovieTvHome& home, const std::string& id);

// Build the library query and its controls from the same supported options.
MovieTvResult<std::string> libraryPath(MovieTvLibrary::Type type, const MovieTvQuery& query, MovieTvPage& page);
std::string listPath(const MovieTvHome& home, const MovieTvQuery& query);

// A short window is valid if it advances and preserves absolute offsets.
std::optional<int> window(const server_json::json& data, int offset, int limit);

}  // namespace jellyfin
