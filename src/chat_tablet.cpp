// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "chat_tablet.h"

#include "eye_state.h"
#include "frame_scene.h"
#include "menu_command.h"
#include "menu_view.h"
#include "relay_link.h"
#include "settings.h"
#include "strings.h"
#include "vr_space.h"

#include <algorithm>
#include <cmath>
#include <sstream>

namespace {

constexpr double kRedraw = 0.25;  // seconds between two drawings, at least
constexpr double kSoon = 5;       // seconds ahead that emotes are asked for, as far as Relay sends

constexpr float kDegrees = kPi / 180;
// Its first place: this wide and this far away (metres). From the line to
// the middle of the picture: to the right, and down until it clears the
// picture by kGap, within these.
constexpr float kWidth = 0.34f, kDistance = 0.85f;
constexpr float kRight = 25 * kDegrees, kGap = 2 * kDegrees;
constexpr float kLeastDown = 25 * kDegrees, kMostDown = 35 * kDegrees;
constexpr float kUnseen = 10 * kDegrees;  // this far out of view it isn't drawn
constexpr float kOutline = 0.01f;  // the held tablet's, of its width

std::string sentence(const ChatState& state, bool empty) {
  if (!state.text.empty()) return state.text;
  const ChatStrings& t = strings().chat;
  switch (state.link) {
    case ChatState::Link::Connecting: return t.connecting;
    case ChatState::Link::Waiting: return t.waiting;
    case ChatState::Link::None: return t.none;
    case ChatState::Link::Ready: break;
  }
  return empty ? t.empty : "";
}

// The first place: facing the viewer, upright as the head is now. None while
// the viewer looks straight up or down from the picture.
std::optional<ChatPlace> firstPlace(const VideoDraw& video, Vec3 head, Quat rotated) {
  const bool flat = video.format.projection == Projection::Flat;
  const ScreenSurface screen = shownSurface(video.screen, video.shown);
  const Vec3 ahead = flat ? screen.point(0, 0) - head : transformDir(video.screen.rotation(), {0, 0, -1});
  Mat4 view;
  if (!facingBasis(normalize(ahead) * -1, transformDir(rotation(rotated), {0, 1, 0}), view)) return {};
  ChatPlace place{{}, kWidth};
  float down = kLeastDown;
  if (flat) {
    const Vec3 edge = transformDir(transposedRotation(view), screen.point(0, -screen.height() / 2) - head);
    down = std::clamp(std::atan2(-edge.y, -edge.z) + kGap + std::atan(place.height() / 2 / kDistance),
                      kLeastDown, kMostDown);
  }
  const Vec3 back = transformDir(
      view, {-std::sin(kRight) * std::cos(down), std::sin(down), std::cos(kRight) * std::cos(down)});
  Mat4 facing;
  if (!facingBasis(back, transformDir(view, {0, 1, 0}), facing)) return {};
  place.pose = translation(head - back * kDistance) * facing;
  return place;
}

// Settings::chatPlace: the middle, where it faces, its up and its width.
std::string placeText(const ChatPlace& place) {
  std::ostringstream out;
  for (const Vec3 v : {transformPoint(place.pose, {}), transformDir(place.pose, {0, 0, 1}),
                       transformDir(place.pose, {0, 1, 0})})
    out << v.x << " " << v.y << " " << v.z << " ";
  out << place.width;
  return out.str();
}

std::optional<ChatPlace> readPlace(const std::string& text) {
  std::istringstream in(text);
  Vec3 middle, back, up;
  ChatPlace place;
  for (Vec3* v : {&middle, &back, &up}) in >> v->x >> v->y >> v->z;
  if (!(in >> place.width) || !facingBasis(normalize(back), up, place.pose)) return {};
  place.pose = translation(middle) * place.pose;
  return place;
}

bool seen(const EyeMatrices& eye, const ChatPlace& place) {
  const Vec3 to = transformPoint(eye.view, transformPoint(place.pose, {}));
  const float half = std::hypot(place.width, place.height()) / 2;
  const float margin = kUnseen + std::atan(half / std::max(length(to), 0.01f));
  const float across = std::atan2(to.x, -to.z), up = std::atan2(to.y, -to.z);
  return across > std::atan(eye.tanLeft) - margin && across < std::atan(eye.tanRight) + margin &&
         up > std::atan(eye.tanDown) - margin && up < std::atan(eye.tanUp) + margin;
}

// Shown while it is held: with the menu closed the controllers aren't drawn.
QuadsItem outlineOf(const ChatPlace& place) {
  const float x = place.width / 2, y = place.height() / 2, thick = kOutline * place.width;
  QuadsItem outline;
  const auto side = [&](float left, float right, float bottom, float top) {
    Quad& quad = outline.quads.emplace_back(
        Quad{{{left, bottom, 0}, {right, bottom, 0}, {left, top, 0}, {right, top, 0}}});
    for (Vec3& corner : quad) corner = transformPoint(place.pose, corner);
  };
  side(-x - thick, x + thick, y, y + thick);
  side(-x - thick, x + thick, -y - thick, -y);
  side(-x - thick, -x, -y, y);
  side(x, x + thick, -y, y);
  return outline;
}

}  // namespace

void ChatTablet::update(const Frame& frame) {
  const bool wanted = settings_.chat && frame.allowed && !relay_.chat().empty();
  Shown* shown = std::get_if<Shown>(&state_);
  if (shown && (!wanted || shown->video != relay_.chat())) {
    relay_.stopChat();
    if (shown->grab.hand()) remember(*shown->place);
    shown->log.rest(frame.position, ChatPage::kMessages);
    state_ = Hidden{std::move(shown->video), std::move(shown->log), std::move(shown->pictures)};
    shown = nullptr;
  }
  if (Hidden* hidden = std::get_if<Hidden>(&state_)) {
    if (hidden->video != relay_.chat()) *hidden = {relay_.chat(), {}, {}};
    if (!wanted) return;
    Hidden was = std::move(*hidden);
    shown = &state_.emplace<Shown>(uploader_, std::move(was));
    relay_.startChat();
  }
  if (frame.moving) shown->clock += frame.now - shown->clockAt;
  shown->clockAt = frame.now;
  const bool came = shown->take(relay_, frame);
  if (std::exchange(shown->newPage, false) || came) shown->ask(relay_, frame);
  if (!shown->inView || frame.now < shown->drawAt || !shown->page.ready()) return;
  const bool linesMove = shown->log.changed(frame.position);
  if (!linesMove && !shown->pictures.changed() && !shown->motion.changed()) return;
  shown->drawAt = frame.now + kRedraw;
  std::vector<ChatMessage> messages = shown->log.shown(frame.position, ChatPage::kMessages);
  std::string below = sentence(shown->log.state(), messages.empty());
  ChatPictures::Used pictures = shown->pictures.use(messages, linesMove);
  ChatMotion::Used strips = shown->motion.use(messages, pictures);
  shown->page.draw(std::move(messages), std::move(pictures), std::move(strips), std::move(below));
}

void ChatTablet::showPage() {
  Shown* shown = std::get_if<Shown>(&state_);
  if (shown && shown->page.finish()) shown->newPage = true;
}

bool ChatTablet::Shown::take(RelayLink& relay, const Frame& frame) {
  RelayLink::ChatNews news = relay.takeChat();
  if (news.answers.empty() && news.pictures.empty()) return false;
  for (ChatAnswer& answer : news.answers) {
    pictures.renew(answer.messages, frame.now);
    log.take(std::move(answer));
  }
  for (ChatPictureAnswer& answer : news.pictures) {
    if (answer.ask.moving) {
      motion.take(answer, frame.now);
      movingAsked = false;
    } else {
      stillAsked.erase(std::remove(stillAsked.begin(), stillAsked.end(), answer.ask.key), stillAsked.end());
      pictures.take(answer.ask.key, std::move(answer.picture), frame.now);
    }
  }
  return true;
}

// For those on the tablet and those that soon will be. Frames only for those
// that will move there, one emote after another, as Relay makes them.
void ChatTablet::Shown::ask(RelayLink& relay, const Frame& frame) {
  std::vector<const ChatMessage::Part*> moving;
  const auto add = [&](const ChatMessage& m, size_t& panels) {
    for (const ChatMessage::Part& part : m.parts) {
      if (part.picture.empty()) continue;
      if (stillAsked.size() + 1 < RelayLink::kPictures && pictures.wanted(part.picture) &&
          std::find(stillAsked.begin(), stillAsked.end(), part.picture) == stillAsked.end()) {
        relay.askPicture({part.picture});
        stillAsked.push_back(part.picture);
      }
      if (!part.moves || m.removed || panels == 0 || !motion.mayMove(part.picture)) continue;
      --panels;
      if (pictures.has(part.picture)) moving.push_back(&part);
    }
  };
  const auto shown = log.newest(frame.position, ChatPage::kMessages);
  size_t panels = ChatPage::kPanels, none = 0;
  for (size_t i = 0; i < shown.size(); ++i) add(*shown[i], i < page.messages() ? panels : none);
  for (const ChatMessage* m : log.soon(frame.position, kSoon)) {
    panels = ChatPage::kPanels;  // it will be the newest
    add(*m, panels);
  }
  if (movingAsked) return;
  if (std::string key = motion.next(moving, frame.now); !key.empty()) {
    relay.askPicture({std::move(key), true});
    movingAsked = true;
  }
}

// Always as many once an emote has moved, so that one more or less isn't a
// reason to draw a frame.
void ChatTablet::Shown::addEmotes(FrameScene& scene) const {
  if (!motion.any()) return;
  const std::vector<ChatPage::Panel>& panels = page.panels();
  for (size_t i = 0; i < ChatPage::kPanels; ++i) {
    PanelItem item;
    item.withNextFrame = true;
    if (i < panels.size()) {
      const ChatPage::Panel& p = panels[i];
      item.texture = p.strip->canvas.texture();
      p.strip->at(clock, item.uv[2], item.uv[3]);
      const Vec3 middle{(p.x + p.width / 2 - 0.5f) * place->width, (0.5f - p.y - p.height / 2) * place->height(), 0};
      item.model = place->pose * translation(middle) *
                   scaling(p.width * place->width, p.height * place->height(), 1);
    }
    scene.overlays.push_back(item);
  }
}

void ChatTablet::fill(MenuView& view) const {
  view.chat = relay_.chat().empty() ? std::nullopt : std::optional(settings_.chat);
}

bool ChatTablet::handle(const MenuCommand& command) {
  if (command.type != MenuCommand::BringChat) return false;
  settings_.chat = true;
  settings_.chatPlace.clear();
  saveSettings(settings_);
  if (Shown* shown = std::get_if<Shown>(&state_)) {
    shown->place.reset();
    shown->grab = {};
  }
  return true;
}

void ChatTablet::remember(const ChatPlace& place) {
  settings_.chatPlace =
      placeText({transposedRotation(heading_) * translation(anchor_ * -1) * place.pose, place.width});
  saveSettings(settings_);
}

void ChatTablet::recentred(Vec3 head, const Mat4& heading) {
  anchor_ = head;
  heading_ = heading;
  Shown* shown = std::get_if<Shown>(&state_);
  if (shown && !shown->grab.hand()) shown->place.reset();
}

void ChatTablet::handInput(const ControllerState& input, const ControllerState& raw, ChatGrab::Frame frame,
                           ControlInput& controls) {
  Shown* shown = std::get_if<Shown>(&state_);
  if (!shown || !shown->place) return;
  frame.visible = shown->inView;
  const std::optional<int> before = shown->grab.hand();
  shown->grab.update(input, raw, frame, controls, *shown->place);
  const std::optional<int> after = shown->grab.hand();
  if (before == after) return;
  for (const std::optional<int> hand : {before, after})
    if (hand) buzz(*hand, 0.25f, 0.012);
  if (after) shown->placedBy.reset();
  else remember(*shown->place);
}

void ChatTablet::addTo(FrameScene& scene, const Viewer& viewer) {
  Shown* shown = std::get_if<Shown>(&state_);
  if (!shown || !scene.video) return;
  const VideoDraw& video = *scene.video;
  auto& place = shown->place;
  const Shown::Picture picture{video.format.projection, video.screen.size, video.screen.anchorPosition};
  if (viewer.headValid &&
      (place ? shown->placedBy && !(*shown->placedBy == picture) : video.texture != nullptr)) {
    if (auto kept = readPlace(settings_.chatPlace)) {
      kept->pose = translation(anchor_) * heading_ * kept->pose;
      place = kept;
      shown->placedBy.reset();
    } else if (const auto first = firstPlace(video, viewer.head, viewer.rotation)) {
      place = first;
      shown->placedBy = picture;
    }
  }
  if (!place) return;
  shown->inView = std::any_of(viewer.eyes, viewer.eyes + viewer.eyeCount,
                              [&](const EyeMatrices& eye) { return seen(eye, *place); });
  if (!shown->inView || !shown->page.texture()) return;
  PanelItem item;
  item.texture = shown->page.texture();
  item.model = place->pose * scaling(place->width, place->height(), 1);
  scene.overlays.push_back(item);
  shown->addEmotes(scene);
  if (shown->grab.hand()) scene.overlays.push_back(outlineOf(*place));
}
