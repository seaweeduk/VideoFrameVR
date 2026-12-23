// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "movietv_client.h"

namespace mediabrowser {

struct Api;

class Client : public MovieTvClient {
 public:
  using Cancel = MovieTvBrowse::Cancel;

  explicit Client(const Api& api) : api(api) {}
  MovieTvResult<std::vector<Found>> discover(Cancel cancel) const override;
  MovieTvResult<Checked> inspect(const Found& target, const std::string& unverifiedHost,
                                 Cancel cancel) const override;
  MovieTvResult<Candidates> signInAt(Checked target, const MovieTvLogin::Credentials& credentials,
                                     ShowCode show, Cancel cancel) const override;

  MovieTvResult<MovieTvHome> home(const MovieTvServer& server, const MovieTvOrigin& origin,
                                  Cancel cancel) const override;
  MovieTvResult<MovieTvPage> page(const MovieTvServer& server, const MovieTvOrigin& origin,
                                  const MovieTvHome& home, const MovieTvQuery& query,
                                  int offset, int limit, Cancel cancel) const override;
  MovieTvResult<MovieTvTitle> title(const MovieTvServer& server, const MovieTvOrigin& origin,
                                    const MovieTvHome& home, const std::string& id, Cancel cancel) const override;
  MovieTvResult<std::vector<MovieTvLetter>> letters(const MovieTvServer& server, const MovieTvOrigin& origin,
                                                    const MovieTvHome& home, const MovieTvQuery& query,
                                                    Cancel cancel) const override;
  MovieTvResult<std::vector<MovieTvChoice>> choices(const MovieTvServer& server, const MovieTvOrigin& origin,
                                                    const MovieTvHome& home, const MovieTvQuery& query,
                                                    const std::string& filter, Cancel cancel) const override;
  MovieTvResult<std::vector<MovieTvShelf>> search(const MovieTvServer& server, const MovieTvOrigin& origin,
                                                  const MovieTvHome& home, const std::string& text,
                                                  int limit, Cancel cancel) const override;
  MovieTvResult<std::string> picture(const MovieTvServer& server, const MovieTvOrigin& origin,
                                     const std::string& ref, int width, int height, Cancel cancel) const override;
  PictureWorker pictureWorker() const override;
  std::optional<MovieTvError> change(const MovieTvServer& server, const MovieTvOrigin& origin,
                                      const MovieTvChange& change, Cancel cancel) const override;

 private:
  const Api& api;
};

}  // namespace mediabrowser
