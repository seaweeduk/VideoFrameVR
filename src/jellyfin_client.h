#pragma once

#include "movietv_client.h"

class JellyfinClient final : public MovieTvClient {
 public:
  using Cancel = MovieTvBrowse::Cancel;

  const MovieTvService& service() const override;
  StreamPresets presets(const MovieTvServer& server) const override;
  MovieTvResult<std::vector<Found>> discover(Cancel cancel) const override;
  MovieTvResult<Checked> inspect(const Found& target, const std::string& unverifiedHost,
                                 Cancel cancel) const override;
  MovieTvResult<Candidates> signInAt(Checked target, const MovieTvLogin::Credentials& credentials,
                                     ShowCode show, Cancel cancel) const override;
  MovieTvResult<Ready> connect(MovieTvServer server, Cancel cancel) const override;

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
