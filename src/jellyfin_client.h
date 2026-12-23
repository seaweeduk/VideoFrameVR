// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "mediabrowser_client.h"

class JellyfinClient final : public mediabrowser::Client {
 public:
  JellyfinClient();
  const MovieTvService& service() const override;
  StreamPresets presets(const MovieTvServer& server) const override;
  MovieTvResult<Ready> connect(MovieTvServer server, Cancel cancel) const override;
  std::optional<MovieTvError> change(const MovieTvServer& server, const MovieTvOrigin& origin,
                                      const MovieTvChange& change, Cancel cancel) const override;
  MovieTvResult<MovieTvDeletePlan> prepareDelete(const MovieTvServer&, const MovieTvOrigin&,
                                                 const MovieTvHome&, const MovieTvDeleteTarget&, Cancel) const override;
  std::optional<MovieTvError> deleteItem(const MovieTvServer&, const MovieTvOrigin&,
                                         const MovieTvDeleteTarget&, Cancel) const override;

  MovieTvResult<MovieTvDelivery> negotiate(const MovieTvServer& server, const MovieTvOrigin& origin,
                                           const MovieTvTitle& title, const StreamRequest& request,
                                           const Decodes& decodes, const StreamCleanup& cleanup,
                                           Cancel cancel) const override;
  MovieTvResult<TitleTimeline> timeline(const MovieTvServer& server, const MovieTvOrigin& origin,
                                        const MovieTvTitle& title, const MovieTvVersion& version,
                                        Cancel cancel) const override;
  Preview preview(const MovieTvPlay& play) const override;
  SubtitleSearch::Result<SubtitleSearch::Hits> findSubtitles(
      const MovieTvServer&, const MovieTvOrigin&, const MovieTvPlay&, const MovieTvPart&,
      const std::string& language, Cancel) const override;
  SubtitleSearch::Result<SubtitleFile> fetchSubtitle(
      const MovieTvServer&, const MovieTvOrigin&, const MovieTvPlay&, const MovieTvPart&,
      const SubtitleHit&, Cancel) const override;
  std::optional<MovieTvError> report(const MovieTvServer& server, const MovieTvOrigin& origin,
                                      const MovieTvPlay& play, const PlaybackReporter::Report& event,
                                      Cancel cancel) const override;
  MovieTvResult<MovieTvFile> download(const MovieTvServer& server, const MovieTvOrigin& origin,
                                      const MovieTvTitle& title, const std::string& version,
                                      const Decodes& decodes, Cancel cancel) const override;
  BookmarkReader bookmarkReader() const override;
  std::optional<MovieTvError> saveProgress(const MovieTvServer& server, const MovieTvOrigin& origin,
                                           const MovieTvPlay& play, const MovieTvEdit& edit,
                                           Cancel cancel) const override;
};

const MovieTvClient& jellyfinClient();
