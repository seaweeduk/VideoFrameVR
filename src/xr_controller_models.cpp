// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "xr_controller_models.h"

#include "xr_util.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <exception>

namespace {

bool same(const XrUuidEXT& a, const XrUuidEXT& b) { return std::memcmp(a.data, b.data, sizeof a.data) == 0; }

}  // namespace

void XrControllerModels::enableExtensions(const std::function<bool(const char*)>& offered,
                                          std::vector<const char*>& enabledExts) {
  const char* const needed[] = {XR_EXT_UUID_EXTENSION_NAME, XR_EXT_RENDER_MODEL_EXTENSION_NAME,
                                XR_EXT_INTERACTION_RENDER_MODEL_EXTENSION_NAME};
  enabled_ = std::all_of(std::begin(needed), std::end(needed), offered);
  if (enabled_) enabledExts.insert(enabledExts.end(), std::begin(needed), std::end(needed));
}

void XrControllerModels::create(XrInstance instance, XrSession session, XrSpace localSpace) {
  instance_ = instance;
  session_ = session;
  localSpace_ = localSpace;
  if (!enabled_) return;
  auto find = [&](const char* name, auto& function) {
    return xrCheck(instance, xrGetInstanceProcAddr(instance, name,
                                                   reinterpret_cast<PFN_xrVoidFunction*>(&function)),
                   name);
  };
  enabled_ = find("xrEnumerateInteractionRenderModelIdsEXT", enumerateIds_) &&
             find("xrGetRenderModelPoseTopLevelUserPathEXT", topLevelUserPath_) &&
             find("xrCreateRenderModelEXT", createModel_) &&
             find("xrDestroyRenderModelEXT", destroyModel_) &&
             find("xrGetRenderModelPropertiesEXT", modelProperties_) &&
             find("xrCreateRenderModelSpaceEXT", createSpace_) &&
             find("xrGetRenderModelStateEXT", modelState_) &&
             find("xrCreateRenderModelAssetEXT", createAsset_) &&
             find("xrDestroyRenderModelAssetEXT", destroyAsset_) &&
             find("xrGetRenderModelAssetDataEXT", assetData_) &&
             find("xrGetRenderModelAssetPropertiesEXT", assetProperties_) &&
             xrCheck(instance, xrStringToPath(instance, "/user/hand/left", &handPaths_[0]), "hand path") &&
             xrCheck(instance, xrStringToPath(instance, "/user/hand/right", &handPaths_[1]), "hand path");
}

void XrControllerModels::destroy() {
  for (Entry& entry : entries_) {
    if (entry.beingRead()) {
      const Read read = entry.reading.get();
      entry.handle = read.handle;
      entry.space = read.space;
    }
    release(entry);
  }
  entries_.clear();
}

void XrControllerModels::release(Entry& entry) {
  if (entry.space != XR_NULL_HANDLE) xrDestroySpace(entry.space);
  if (entry.handle != XR_NULL_HANDLE) destroyModel_(entry.handle);
  entry.space = XR_NULL_HANDLE;
  entry.handle = XR_NULL_HANDLE;
}

void XrControllerModels::update(XrTime time, bool focused) {
  for (Held& held : held_) held.model.reset();
  // The runtime places them only for the app with input focus.
  if (!enabled_ || !wanted_ || !focused) return;
  if (!listed_) list();
  for (size_t i = entries_.size(); i-- > 0;) {
    Entry& entry = entries_[i];
    if (entry.beingRead()) finish(entry);
    if (entry.stage == Stage::Ready) place(entry, time);
    if (entry.stage == Stage::Gone) entries_.erase(entries_.begin() + i);
  }
}

void XrControllerModels::list() {
  const XrInteractionRenderModelIdsEnumerateInfoEXT info{
      XR_TYPE_INTERACTION_RENDER_MODEL_IDS_ENUMERATE_INFO_EXT};
  uint32_t count = 0;
  if (XR_FAILED(enumerateIds_(session_, &info, 0, &count, nullptr))) return;
  std::vector<XrRenderModelIdEXT> ids(count);
  if (count > 0 && XR_FAILED(enumerateIds_(session_, &info, count, &count, ids.data()))) return;
  ids.resize(count);
  listed_ = true;
  for (Entry& entry : entries_) {
    if (std::find(ids.begin(), ids.end(), entry.id) != ids.end()) continue;
    // One still being read goes once it is read.
    if (entry.stage == Stage::Reading) {
      entry.stage = Stage::Abandoned;
    } else if (entry.stage != Stage::Abandoned) {
      release(entry);
      entry.stage = Stage::Gone;
    }
  }
  std::vector<XrUuidEXT> known;
  for (const Asset& asset : assets_) known.push_back(asset.id);
  for (XrRenderModelIdEXT id : ids) {
    if (std::any_of(entries_.begin(), entries_.end(), [&](const Entry& e) { return e.id == id; }))
      continue;
    Entry entry;
    entry.id = id;
    entry.reading = std::async(std::launch::async, [this, id, known] { return read(id, known); });
    entries_.push_back(std::move(entry));
  }
}

XrControllerModels::Read XrControllerModels::read(XrRenderModelIdEXT id,
                                                  const std::vector<XrUuidEXT>& known) const {
  Read out;
  // No glTF extensions: the runtime then gives a file that needs none.
  XrRenderModelCreateInfoEXT info{XR_TYPE_RENDER_MODEL_CREATE_INFO_EXT};
  info.renderModelId = id;
  XrRenderModelPropertiesEXT properties{XR_TYPE_RENDER_MODEL_PROPERTIES_EXT};
  XrRenderModelSpaceCreateInfoEXT spaceInfo{XR_TYPE_RENDER_MODEL_SPACE_CREATE_INFO_EXT};
  if (XR_FAILED(createModel_(session_, &info, &out.handle)) ||
      XR_FAILED(modelProperties_(out.handle, nullptr, &properties)) ||
      (spaceInfo.renderModel = out.handle, XR_FAILED(createSpace_(session_, &spaceInfo, &out.space)))) {
    out.error = "the runtime did not make it";
    return out;
  }
  out.id = properties.cacheId;
  out.movingNodes = properties.animatableNodeCount;
  const bool had = std::any_of(known.begin(), known.end(),
                               [&](const XrUuidEXT& k) { return same(k, out.id); });
  if (had) return out;
  // Whatever the file holds, reading it must not end the app: an exception
  // would be thrown again on the render thread, where the result is taken.
  try {
    out.fileRead = readFile(out);
  } catch (const std::exception& e) {
    out.fileRead = false;
    out.error = e.what();
  }
  return out;
}

bool XrControllerModels::readFile(Read& out) const {
  XrRenderModelAssetCreateInfoEXT info{XR_TYPE_RENDER_MODEL_ASSET_CREATE_INFO_EXT};
  info.cacheId = out.id;
  XrRenderModelAssetEXT asset = XR_NULL_HANDLE;
  if (XR_FAILED(createAsset_(session_, &info, &asset))) {
    out.error = "the runtime has no file for it";
    return false;
  }
  XrRenderModelAssetDataEXT data{XR_TYPE_RENDER_MODEL_ASSET_DATA_EXT};
  std::vector<uint8_t> file;
  std::vector<XrRenderModelAssetNodePropertiesEXT> names(out.movingNodes);
  XrRenderModelAssetPropertiesEXT properties{XR_TYPE_RENDER_MODEL_ASSET_PROPERTIES_EXT};
  properties.nodePropertyCount = out.movingNodes;
  properties.nodeProperties = names.data();
  bool ok = XR_SUCCEEDED(assetData_(asset, nullptr, &data));
  if (ok) {
    file.resize(data.bufferCountOutput);
    data.bufferCapacityInput = data.bufferCountOutput;
    data.buffer = file.data();
    ok = XR_SUCCEEDED(assetData_(asset, nullptr, &data)) &&
         (names.empty() || XR_SUCCEEDED(assetProperties_(asset, nullptr, &properties)));
  }
  destroyAsset_(asset);
  if (!ok) {
    out.error = "the runtime did not hand its file over";
    return false;
  }
  auto model = std::make_shared<ControllerModel>();
  if (!readControllerModel(file.data(), file.size(), *model, out.error)) return false;
  out.asset.id = out.id;
  for (XrRenderModelAssetNodePropertiesEXT& name : names) {
    name.uniqueName[sizeof name.uniqueName - 1] = 0;
    const auto node = std::find_if(model->nodes.begin(), model->nodes.end(),
                                   [&](const ControllerModel::Node& n) { return n.name == name.uniqueName; });
    out.asset.nodes.push_back(node == model->nodes.end()
                                  ? std::nullopt
                                  : std::optional<size_t>(node - model->nodes.begin()));
  }
  out.asset.model = std::move(model);
  return true;
}

void XrControllerModels::finish(Entry& entry) {
  if (entry.reading.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
  Read read = entry.reading.get();
  entry.handle = read.handle;
  entry.space = read.space;
  if (entry.stage == Stage::Abandoned) {
    release(entry);
    entry.stage = Stage::Gone;
    return;
  }
  const auto asset = std::find_if(assets_.begin(), assets_.end(),
                                  [&](const Asset& a) { return same(a.id, read.id); });
  if (asset != assets_.end()) {
    entry.asset = static_cast<size_t>(asset - assets_.begin());
  } else if (read.fileRead) {
    entry.asset = assets_.size();
    assets_.push_back(std::move(read.asset));
  } else {
    std::fprintf(stderr, "Controller model: not shown, %s\n", read.error.c_str());
    release(entry);
    entry.stage = Stage::Failed;
    return;
  }
  entry.states.resize(read.movingNodes);
  entry.stage = Stage::Ready;
}

void XrControllerModels::place(Entry& entry, XrTime time) {
  XrPath path = XR_NULL_PATH;
  XrInteractionRenderModelTopLevelUserPathGetInfoEXT info{
      XR_TYPE_INTERACTION_RENDER_MODEL_TOP_LEVEL_USER_PATH_GET_INFO_EXT};
  info.topLevelUserPathCount = 2;
  info.topLevelUserPaths = handPaths_;
  if (XR_FAILED(topLevelUserPath_(entry.handle, &info, &path)) || path == XR_NULL_PATH) return;
  Held& held = held_[path == handPaths_[1] ? 1 : 0];
  if (held.model) return;  // one model a hand
  // Drawn only where it is known to be: a remembered or guessed place
  // would leave it hanging in the air.
  XrSpaceLocation location{XR_TYPE_SPACE_LOCATION};
  const XrSpaceLocationFlags tracked =
      XR_SPACE_LOCATION_POSITION_VALID_BIT | XR_SPACE_LOCATION_ORIENTATION_VALID_BIT |
      XR_SPACE_LOCATION_POSITION_TRACKED_BIT | XR_SPACE_LOCATION_ORIENTATION_TRACKED_BIT;
  if (XR_FAILED(xrLocateSpace(entry.space, localSpace_, time, &location)) ||
      (location.locationFlags & tracked) != tracked)
    return;
  const Asset& asset = assets_[*entry.asset];
  XrRenderModelStateGetInfoEXT stateInfo{XR_TYPE_RENDER_MODEL_STATE_GET_INFO_EXT};
  stateInfo.displayTime = time;
  XrRenderModelStateEXT state{XR_TYPE_RENDER_MODEL_STATE_EXT};
  state.nodeStateCount = static_cast<uint32_t>(entry.states.size());
  state.nodeStates = entry.states.data();
  // A model with moving parts is not drawn without their state: the file
  // also holds parts the runtime keeps hidden (SteamVR's status mark).
  if (!entry.states.empty() && XR_FAILED(modelState_(entry.handle, &stateInfo, &state))) return;
  held.moved.assign(asset.model->nodes.size(), NodePlace{});
  for (size_t i = 0; i < entry.states.size() && i < asset.nodes.size(); ++i) {
    if (!asset.nodes[i]) continue;
    const XrPosef& pose = entry.states[i].nodePose;
    held.moved[*asset.nodes[i]] = {translation(toVec3(pose.position)) * rotation(toQuat(pose.orientation)),
                                  true, entry.states[i].isVisible != XR_FALSE};
  }
  held.pose = translation(toVec3(location.pose.position)) * rotation(toQuat(location.pose.orientation));
  held.model = asset.model;
}
