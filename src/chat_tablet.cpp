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
constexpr float kText = 0.75f;  // its size at 100 %, of the menu's
// The outline of the held tablet, and of one offered to a hand (layout pixels).
constexpr float kHeldOutline = 4.4f, kOfferedOutline = 2.2f, kOfferedOpacity = 0.6f;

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
  ChatPlace place{{}, kWidth / ChatPage::kFirst.width};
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

// Settings::chatPlace: the middle, where it faces, its up, its width and its
// page's size, which was always the first one before it was written here.
std::string placeText(const ChatPlace& place) {
  std::ostringstream out;
  for (const Vec3 v : {transformPoint(place.pose, {}), transformDir(place.pose, {0, 0, 1}),
                       transformDir(place.pose, {0, 1, 0})})
    out << v.x << " " << v.y << " " << v.z << " ";
  out << place.width() << " " << place.page.width << " " << place.page.height;
  return out.str();
}

std::optional<ChatPlace> readPlace(const std::string& text) {
  std::istringstream in(text);
  Vec3 middle, back, up;
  ChatPlace place;
  float width = 0;
  for (Vec3* v : {&middle, &back, &up}) in >> v->x >> v->y >> v->z;
  if (!(in >> width) || !facingBasis(normalize(back), up, place.pose)) return {};
  if (ChatPage::Size page; in >> page.width >> page.height) place.page = ChatPage::clamped(page);
  place.scale = width / place.page.width;
  place.pose = translation(middle) * place.pose;
  return place;
}

bool seen(const EyeMatrices& eye, const ChatPlace& place) {
  const Vec3 to = transformPoint(eye.view, transformPoint(place.pose, {}));
  const float half = std::hypot(place.width(), place.height()) / 2;
  const float margin = kUnseen + std::atan(half / std::max(length(to), 0.01f));
  const float across = std::atan2(to.x, -to.z), up = std::atan2(to.y, -to.z);
  return across > std::atan(eye.tanLeft) - margin && across < std::atan(eye.tanRight) + margin &&
         up > std::atan(eye.tanDown) - margin && up < std::atan(eye.tanUp) + margin;
}

// With the menu closed the controllers and the pointer aren't drawn: this
// alone shows what a hand has or can pick up.
QuadsItem outlineOf(const ChatPlace& place, float width, float opacity) {
  const float x = place.width() / 2, y = place.height() / 2, thick = width * place.scale;
  QuadsItem outline{{}, opacity};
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
  const bool visible = settings_.chat || frame.peeked;
  const bool wanted = frame.allowed && !relay_.chat().empty() && (visible || frame.peekable);
  Open* open = std::get_if<Open>(&state_);
  if (open && (!wanted || open->video != relay_.chat())) {
    relay_.stopChat();
    hide(*open);
    open->log.rest(frame.position, ChatPage::kMessages);
    state_ = Closed{std::move(open->video), std::move(open->log), std::move(open->pictures)};
    open = nullptr;
  }
  if (Closed* closed = std::get_if<Closed>(&state_)) {
    if (closed->video != relay_.chat()) *closed = {relay_.chat(), {}, {}};
    if (!wanted) return;
    Closed was = std::move(*closed);
    open = &state_.emplace<Open>(uploader_, std::move(was));
    relay_.startChat();
  }
  if (!visible) {
    hide(*open);
  } else if (!open->visible) {
    open->visible = open->newPage = true;
    open->inView = true;  // drawn now; addTo() sees whether it is
  }
  if (frame.known) {
    open->position = frame.position;
  } else if (open->position) {  // the same video opens again, maybe on another clock
    open->log.rest(*open->position, ChatPage::kMessages);
    open->position.reset();
  }
  if (frame.moving) open->clock += frame.now - open->clockAt;
  open->clockAt = frame.now;
  const bool came = open->take(relay_, frame);
  if (std::exchange(open->newPage, false) || came) open->ask(relay_, frame);
  if (!open->inView || !open->place || !open->page.ready()) return;
  const ChatPage::Size size = open->place->page;
  const bool resized = !(size == open->page.size());  // by a corner: drawn at once
  if (frame.now < open->drawAt && !resized) return;
  const bool linesMove = open->log.changed(frame.position);
  const float textSize = kText * settings_.chatTextSize / 100;
  if (!linesMove && !resized && !open->pictures.changed() && !open->motion.changed() &&
      textSize == open->page.textSize())
    return;
  open->drawAt = frame.now + kRedraw;
  std::vector<ChatMessage> messages = open->log.shown(frame.position, ChatPage::kMessages);
  std::string below = sentence(open->log.state(), messages.empty());
  ChatPictures::Used pictures = open->pictures.use(messages, linesMove);
  ChatMotion::Used strips = open->motion.use(messages, pictures);
  open->page.draw(std::move(messages), std::move(pictures), std::move(strips), std::move(below), textSize,
                  size);
}

void ChatTablet::hide(Open& open) {
  letGo(open);
  open.place.reset();
  open.visible = open.inView = false;
}

void ChatTablet::letGo(Open& open) {
  if (open.grab.active()) {
    open.place->pose = open.grab.rest(open.place->pose);
    remember(*open.place);
  }
  open.grab = {};
  open.offer.hide();
}

void ChatTablet::showPage() {
  Open* open = std::get_if<Open>(&state_);
  if (open && open->page.finish()) open->newPage = true;
}

bool ChatTablet::Open::take(RelayLink& relay, const Frame& frame) {
  RelayLink::ChatNews news = relay.takeChat();
  if (news.answers.empty() && news.pictures.empty()) return false;
  for (ChatAnswer& answer : news.answers) {
    if (!frame.known) {  // placed by the clock before; sent again once the video plays
      answer.restart = false;
      answer.messages.clear();
    }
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
void ChatTablet::Open::ask(RelayLink& relay, const Frame& frame) {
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
  if (movingAsked || !visible) return;
  if (std::string key = motion.next(moving, frame.now); !key.empty()) {
    relay.askPicture({std::move(key), true});
    movingAsked = true;
  }
}

// Always as many once an emote has moved, so that one more or less isn't a
// reason to draw a frame.
void ChatTablet::Open::addEmotes(FrameScene& scene) const {
  if (!motion.any()) return;
  const std::vector<ChatPage::Panel>& panels = page.panels();
  for (size_t i = 0; i < ChatPage::kPanels; ++i) {
    PanelItem item;
    item.withNextFrame = true;
    if (i < panels.size()) {
      const ChatPage::Panel& p = panels[i];
      item.texture = p.strip->canvas.texture();
      p.strip->at(clock, item.uv[2], item.uv[3]);
      const Vec3 middle{(p.x + p.width / 2 - 0.5f) * place->width(),
                        (0.5f - p.y - p.height / 2) * place->height(), 0};
      item.model = place->pose * translation(middle) *
                   scaling(p.width * place->width(), p.height * place->height(), 1);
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
  if (Open* open = std::get_if<Open>(&state_)) {
    open->place.reset();
    open->grab = {};
  }
  return true;
}

void ChatTablet::remember(const ChatPlace& place) {
  settings_.chatPlace =
      placeText({transposedRotation(heading_) * translation(anchor_ * -1) * place.pose, place.scale,
                 place.page});
  saveSettings(settings_);
}

void ChatTablet::recentred(Vec3 head, const Mat4& heading) {
  Open* open = std::get_if<Open>(&state_);
  if (open && !open->grab.hand()) {
    letGo(*open);
    open->place.reset();
  }
  anchor_ = head;
  heading_ = heading;
}

void ChatTablet::handInput(const JobInput& jobs, const ControllerState& raw, ChatGrab::Frame frame,
                           ControlInput& controls, bool (&onMenu)[2]) {
  Open* open = std::get_if<Open>(&state_);
  if (!open || !open->place) return;
  frame.visible = open->inView;
  const bool wasActive = open->grab.active();
  const auto stretching = open->grab.stretching();
  const std::optional<int> before = open->grab.hand();
  open->grab.update(jobs, raw, frame, controls, *open->place);
  const std::optional<int> after = open->grab.hand();
  if (open->corners != frame.menuOpen) {
    open->corners = frame.menuOpen;
    open->offer.hide();
  }
  open->offer.update(open->grab.offered(), frame.now, frame.now);
  if (before != after)
    for (const std::optional<int> hand : {before, after})
      if (hand) buzz(*hand, 0.25f, 0.012);
  for (int h = 0; h < 2; ++h) onMenu[h] |= open->grab.onChat(h);
  if (const auto hand = open->grab.stretching(); hand && hand != stretching) buzz(*hand, 0.25f, 0.012);
  if (open->grab.active()) open->placedBy.reset();
  else if (wasActive) remember(*open->place);
}

void ChatTablet::addTo(FrameScene& scene, const Viewer& viewer) {
  Open* open = std::get_if<Open>(&state_);
  if (!open || !open->visible || !scene.video) return;
  const VideoDraw& video = *scene.video;
  auto& place = open->place;
  const Open::Picture picture{video.format.projection, video.screen.size, video.screen.anchorPosition};
  if (viewer.headValid &&
      (place ? open->placedBy && !(*open->placedBy == picture) : video.texture != nullptr)) {
    if (auto kept = readPlace(settings_.chatPlace)) {
      kept->pose = translation(anchor_) * heading_ * kept->pose;
      place = kept;
      open->placedBy.reset();
    } else if (const auto first = firstPlace(video, viewer.head, viewer.rotation)) {
      place = first;
      open->placedBy = picture;
    }
  }
  if (!place) return;
  open->inView = std::any_of(viewer.eyes, viewer.eyes + viewer.eyeCount,
                             [&](const EyeMatrices& eye) { return seen(eye, *place); });
  if (!open->inView || !open->page.texture()) return;
  PanelItem item;
  item.uv[1] = open->page.shownWidth();
  item.uv[3] = open->page.shownHeight();
  item.model = place->pose * scaling(place->width(), place->height(), 1);
  if (dot(viewer.head - transformPoint(place->pose, {}), transformDir(place->pose, {0, 0, 1})) < 0) {
    item.texture = open->page.back();
    scene.overlays.push_back(item);
  } else {
    item.texture = open->page.texture();
    scene.overlays.push_back(item);
    open->addEmotes(scene);
  }
  if (open->grab.hand()) {
    scene.overlays.push_back(outlineOf(*place, kHeldOutline, 1));
  } else if (open->offer.drawn()) {
    const float opacity = open->offer.value();
    if (!open->corners) {
      scene.overlays.push_back(outlineOf(*place, kOfferedOutline, kOfferedOpacity * opacity));
      return;
    }
    const ScreenSurface surface = place->surface(viewer.head);
    const ScreenCorner bright = open->grab.corner();
    QuadsItem faint{{}, kOfferedOpacity * opacity};
    for (int sx : {-1, 1})
      for (int sy : {-1, 1}) {
        auto handle = cornerHandle(surface, {sx, sy});
        if (sx == bright.sx && sy == bright.sy)
          scene.overlays.push_back(QuadsItem{std::move(handle), opacity});
        else
          faint.quads.insert(faint.quads.end(), handle.begin(), handle.end());
      }
    scene.overlays.push_back(std::move(faint));
  }
}
