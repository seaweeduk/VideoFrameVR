// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "controller_model.h"
#include "xmath.h"
#include "xr_render_model_ext.h"

#include <functional>
#include <future>
#include <memory>
#include <optional>
#include <string>
#include <vector>

// The models of the controllers in the user's hands, as the runtime has
// them (XR_EXT_interaction_render_model): the glTF model of each, where it
// is, and how its parts stand (a trigger pulled, a stick tilted). XrContext
// makes it with its session and updates it each frame
// (XrContext::controllerModels()).
//
// Nothing is asked of the runtime until they are wanted. Then each model is
// read once, on a worker thread (the runtime takes about 50 ms to make one,
// its texture as long to decode), and kept: a controller that sleeps and
// comes back is another model to the runtime, with the file it had.
class XrControllerModels {
 public:
  // What a hand holds this frame.
  struct Held {
    std::shared_ptr<const ControllerModel> model;  // none: nothing to draw (not tracked, not read yet)
    Mat4 pose;                     // the model's space in local space
    std::vector<NodePlace> moved;  // by the model's nodes (placeNodes)
  };

  XrControllerModels() = default;
  XrControllerModels(const XrControllerModels&) = delete;
  XrControllerModels& operator=(const XrControllerModels&) = delete;

  // The runtime offers them.
  bool available() const { return enabled_; }
  // From the next frame on: while wanted, the models are read and placed
  // every frame.
  void want(bool wanted) { wanted_ = wanted; }
  // Hand 0 left, 1 right.
  const Held& held(int hand) const { return held_[hand]; }

 private:
  friend class XrContext;  // its handles live and die with XrContext's session
  // The runtime's model of one controller: read on the worker thread, then
  // placed every frame, or not shown; until the runtime drops it (list()).
  enum class Stage {
    Reading,
    Ready,
    Failed,
    Abandoned,  // dropped while being read: released once read
    Gone,       // released, to be forgotten
  };
  // A model's file as read, shared by every controller with that file.
  struct Asset {
    XrUuidEXT id{};
    std::shared_ptr<const ControllerModel> model;
    // The model's node for each of the runtime's moving ones, if it has one.
    std::vector<std::optional<size_t>> nodes;
  };
  // What the worker thread made.
  struct Read {
    XrRenderModelEXT handle = XR_NULL_HANDLE;
    XrSpace space = XR_NULL_HANDLE;
    XrUuidEXT id{};
    uint32_t movingNodes = 0;
    bool fileRead = false;  // asset holds the file, else another model had read it
    Asset asset;
    std::string error;      // why there is no model
  };
  struct Entry {
    XrRenderModelIdEXT id = 0;
    Stage stage = Stage::Reading;
    std::future<Read> reading;  // while beingRead()
    XrRenderModelEXT handle = XR_NULL_HANDLE;
    XrSpace space = XR_NULL_HANDLE;
    std::optional<size_t> asset;  // in assets_: Ready
    std::vector<XrRenderModelNodeStateEXT> states;
    bool beingRead() const { return stage == Stage::Reading || stage == Stage::Abandoned; }
  };

  // Before the instance: adds the extensions to `enabledExts` if the
  // runtime offers them all.
  void enableExtensions(const std::function<bool(const char*)>& offered,
                        std::vector<const char*>& enabledExts);
  // Once the session and its local space exist. Without one of the
  // extensions' functions there are no models.
  void create(XrInstance instance, XrSession session, XrSpace localSpace);
  // Before the session is destroyed; waits for a model being read.
  void destroy();
  // On XR_TYPE_EVENT_DATA_INTERACTION_RENDER_MODELS_CHANGED_EXT.
  void changed() { listed_ = false; }
  // After the frame's xrSyncActions: what each hand holds at `time`.
  void update(XrTime time, bool focused);

  // The runtime's models now: new ones start being read, gone ones go.
  void list();
  Read read(XrRenderModelIdEXT id, const std::vector<XrUuidEXT>& known) const;
  bool readFile(Read& out) const;
  void finish(Entry& entry);
  void release(Entry& entry);
  void place(Entry& entry, XrTime time);

  bool enabled_ = false;
  bool wanted_ = false;
  bool listed_ = false;  // entries_ are the runtime's models as of its last change
  XrInstance instance_ = XR_NULL_HANDLE;
  XrSession session_ = XR_NULL_HANDLE;
  XrSpace localSpace_ = XR_NULL_HANDLE;
  XrPath handPaths_[2] = {XR_NULL_PATH, XR_NULL_PATH};
  std::vector<Entry> entries_;
  std::vector<Asset> assets_;  // kept for the session: a few megabytes each
  Held held_[2];
  PFN_xrEnumerateInteractionRenderModelIdsEXT enumerateIds_ = nullptr;
  PFN_xrGetRenderModelPoseTopLevelUserPathEXT topLevelUserPath_ = nullptr;
  PFN_xrCreateRenderModelEXT createModel_ = nullptr;
  PFN_xrDestroyRenderModelEXT destroyModel_ = nullptr;
  PFN_xrGetRenderModelPropertiesEXT modelProperties_ = nullptr;
  PFN_xrCreateRenderModelSpaceEXT createSpace_ = nullptr;
  PFN_xrGetRenderModelStateEXT modelState_ = nullptr;
  PFN_xrCreateRenderModelAssetEXT createAsset_ = nullptr;
  PFN_xrDestroyRenderModelAssetEXT destroyAsset_ = nullptr;
  PFN_xrGetRenderModelAssetDataEXT assetData_ = nullptr;
  PFN_xrGetRenderModelAssetPropertiesEXT assetProperties_ = nullptr;
};
