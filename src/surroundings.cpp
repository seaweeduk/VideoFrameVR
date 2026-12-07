#include "surroundings.h"

#include "scene_renderer.h"

void Surroundings::update(const Input& in) {
  shown_ = in.shown ? in.chosen : Environment::None;
  aurora_.seconds = in.now;
  floor_ = in.floor;
}

void Surroundings::addTo(FrameScene& scene) const {
  scene.environment = shown_;
  scene.floor = floor_;
  scene.aurora = aurora_;
}
