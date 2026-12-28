# SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
# SPDX-License-Identifier: GPL-3.0-only

cmake_minimum_required(VERSION 3.20)
project(videoframevr VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

find_package(PkgConfig REQUIRED)
pkg_check_modules(OPENXR REQUIRED IMPORTED_TARGET openxr)
pkg_check_modules(MPV REQUIRED IMPORTED_TARGET mpv)
pkg_check_modules(GLFW REQUIRED IMPORTED_TARGET glfw3)
pkg_check_modules(PANGOCAIRO REQUIRED IMPORTED_TARGET pangocairo)
pkg_check_modules(CURL REQUIRED IMPORTED_TARGET libcurl)
pkg_check_modules(CRYPTO REQUIRED IMPORTED_TARGET libcrypto>=3.0)
pkg_check_modules(ZLIB REQUIRED IMPORTED_TARGET zlib)
pkg_check_modules(ZSTD REQUIRED IMPORTED_TARGET libzstd>=1.4)
pkg_check_modules(RELAY_TLS REQUIRED IMPORTED_TARGET openssl>=3.0)
pkg_check_modules(PIXBUF REQUIRED IMPORTED_TARGET gdk-pixbuf-2.0)
pkg_check_modules(GIO REQUIRED IMPORTED_TARGET gio-2.0)
pkg_check_modules(FFMPEG REQUIRED IMPORTED_TARGET libavformat libavcodec libavutil libswscale)
pkg_check_modules(SQLITE REQUIRED IMPORTED_TARGET sqlite3)
pkg_check_modules(RSVG REQUIRED IMPORTED_TARGET librsvg-2.0)
pkg_check_modules(SMB2 REQUIRED IMPORTED_TARGET libsmb2)
pkg_check_modules(LIBSSH REQUIRED IMPORTED_TARGET libssh>=0.12)
pkg_check_modules(UDFREAD REQUIRED IMPORTED_TARGET libudfread>=1.2)
pkg_check_modules(BLURAY REQUIRED IMPORTED_TARGET libbluray>=1.4)
find_package(nlohmann_json REQUIRED)
# cgltf reads the controllers' models: one header, in include/ or include/cgltf/.
find_path(CGLTF_INCLUDE_DIR cgltf.h PATH_SUFFIXES cgltf)
if(NOT CGLTF_INCLUDE_DIR)
  message(FATAL_ERROR "cgltf.h not found (BUILDING.md)")
endif()
find_package(Threads REQUIRED)
find_package(OpenGL REQUIRED COMPONENTS OpenGL EGL)
find_package(Vulkan REQUIRED)

set(room_dir "${CMAKE_CURRENT_SOURCE_DIR}/packaging/rooms")
set(room_files
  "${room_dir}/hills.room"
  "${room_dir}/lodge.room"
  "${room_dir}/station.room"
  "${room_dir}/treehouse.room"
  "${room_dir}/drive_in.room"
  "${room_dir}/grand_cinema.room"
  "${room_dir}/screening.room"
  "${room_dir}/cinema.room"
  "${room_dir}/independent_cinema.room")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${room_files})
foreach(room IN LISTS room_files)
  file(READ "${room}" magic LIMIT 4 HEX)
  if(NOT magic STREQUAL "56525031") # VRP1
    message(FATAL_ERROR "Run compress-room on ${room} before building (packaging/rooms/README.md)")
  endif()
endforeach()
file(GLOB room_cards CONFIGURE_DEPENDS "${room_dir}/cards/*.jpg")
set_source_files_properties(src/room_asset.cpp PROPERTIES
  OBJECT_DEPENDS "${room_files};${room_cards}"
  COMPILE_DEFINITIONS "ROOM_DIR=\"${room_dir}\"")

add_executable(videoframevr
  src/main.cpp
  src/draw_ahead.cpp
  src/frame_loop.cpp
  src/frame_loop_commands.cpp
  src/frame_loop_input.cpp
  src/frame_loop_menu.cpp
  src/frame_loop_scene.cpp
  src/keyboard_input.cpp
  src/xr_context.cpp
  src/xr_controller_models.cpp
  src/xr_input.cpp
  src/xr_device.cpp
  src/xbvr_client.cpp
  src/xbvr_server.cpp
  src/plex_browse.cpp
  src/plex_client.cpp
  src/plex_connections.cpp
  src/plex_delete.cpp
  src/plex_direct.cpp
  src/plex_discovery.cpp
  src/plex_filters.cpp
  src/plex_hls.cpp
  src/plex_home.cpp
  src/plex_lists.cpp
  src/plex_preview.cpp
  src/plex_transcode.cpp
  src/plex_tunnel.cpp
  src/emby_client.cpp
  src/emby_delete.cpp
  src/emby_preview.cpp
  src/jellyfin_client.cpp
  src/jellyfin_delete.cpp
  src/jellyfin_login.cpp
  src/jellyfin_preview.cpp
  src/jellyfin_subtitles.cpp
  src/mediabrowser_bridge.cpp
  src/mediabrowser_browse.cpp
  src/mediabrowser_changes.cpp
  src/mediabrowser_client.cpp
  src/mediabrowser_direct.cpp
  src/mediabrowser_discovery.cpp
  src/mediabrowser_download.cpp
  src/mediabrowser_filters.cpp
  src/mediabrowser_hls.cpp
  src/mediabrowser_home.cpp
  src/mediabrowser_items.cpp
  src/mediabrowser_lists.cpp
  src/mediabrowser_login.cpp
  src/mediabrowser_media.cpp
  src/mediabrowser_profile.cpp
  src/mediabrowser_progress.cpp
  src/mediabrowser_report.cpp
  src/mediabrowser_request.cpp
  src/video_player.cpp
  src/seek_queue.cpp
  src/player_sleep.cpp
  src/player_stream.cpp
  src/partial_stream.cpp
  src/download_edge.cpp
  src/live_edge.cpp
  src/decoder_holders.cpp
  src/decoder_rescue.cpp
  src/decodes.cpp
  src/steam_players.cpp
  src/deletion.cpp
  src/passthrough.cpp
  src/picture_bars.cpp
  src/launch_dialogs.cpp
  src/menu_opening.cpp
  src/recentering.cpp
  src/app_lock.cpp
  src/gl_util.cpp
  src/autofocus.cpp
  src/bluray.cpp
  src/bluray_disc.cpp
  src/button_jobs.cpp
  src/cairo_canvas.cpp
  src/colour_balance.cpp
  src/controller_bounds.cpp
  src/controller_guide.cpp
  src/openvr_paths.cpp
  src/controller_model.cpp
  src/controller_pass.cpp
  src/controller_view.cpp
  src/view_light.cpp
  src/afterglow.cpp
  src/afterglow_look.cpp
  src/horizon_colour.cpp
  src/image_readback.cpp
  src/aurora.cpp
  src/room_asset.cpp
  src/room_storage.cpp
  src/room_colour.cpp
  src/room_lights.cpp
  src/room_occlusion.cpp
  src/picture_glow.cpp
  src/screen_light.cpp
  src/surroundings.cpp
  src/theatre_look.cpp
  src/aurora_palettes.cpp
  src/steamvr_settings.cpp
  src/control_rules.cpp
  src/controls.cpp
  src/control_socket.cpp
  src/gesture_input.cpp
  src/density_map.cpp
  src/deo_protocol.cpp
  src/color_profile.cpp
  src/chat_grab.cpp
  src/chat_log.cpp
  src/chat_motion.cpp
  src/chat_page.cpp
  src/chat_pictures.cpp
  src/chat_tablet.cpp
  src/relay_link.cpp
  src/relay_worker.cpp
  src/relay_transport.cpp
  src/relay_media.cpp
  src/relay_browse.cpp
  src/relay_directory.cpp
  src/local_relay.cpp
  src/relay_install.cpp
  src/relay_release.cpp
  src/relay_sync.cpp
  src/relay_sources.cpp
  src/deo_remote.cpp
  src/deovr_details.cpp
  src/depth_estimator.cpp
  src/diagnostics.cpp
  src/diagnostics_upload.cpp
  src/direct_depth.cpp
  src/direct_mipmaps.cpp
  src/direct_pipelines.cpp
  src/bars_follow.cpp
  src/bars_probe.cpp
  src/direct_video.cpp
  src/eye_resolution.cpp
  src/eye_evidence.cpp
  src/eye_server.cpp
  src/eye_targets.cpp
  src/file_ops.cpp
  src/file_util.cpp
  src/first_run.cpp
  src/flat_screen.cpp
  src/folder_listing.cpp
  src/focus_controller.cpp
  src/focus_marker.cpp
  src/focus_target.cpp
  src/gaze_guard.cpp
  src/foveation.cpp
  src/frame_reuse.cpp
  src/frame_grabber.cpp
  src/frame_scaler.cpp
  src/png_image.cpp
  src/funscript.cpp
  src/gl_interop.cpp
  src/gpu_context.cpp
  src/gpu_deadline.cpp
  src/hdr_peak.cpp
  src/hdr_picture.cpp
  src/headset_battery.cpp
  src/hints.cpp
  src/intiface.cpp
  src/key_mask.cpp
  src/key_pick.cpp
  src/key_picker.cpp
  src/key_share.cpp
  src/keyframe_grabber.cpp
  src/keyframe_reader.cpp
  src/keyframes.cpp
  src/bars_check.cpp
  src/focus_settings.cpp
  src/video_check.cpp
  src/library.cpp
  src/track_choices.cpp
  src/track_names.cpp
  src/video_settings_json.cpp
  src/library_index.cpp
  src/list_scroll.cpp
  src/location.cpp
  src/accent.cpp
  src/mask_probe.cpp
  src/media_client.cpp
  src/media_decode.cpp
  src/media_server.cpp
  src/movietv_access.cpp
  src/movietv_client.cpp
  src/movietv_delete.cpp
  src/movietv_filters.cpp
  src/movietv_list.cpp
  src/movietv_neighbor.cpp
  src/movietv_offline.cpp
  src/movietv_playback.cpp
  src/movietv_provider.cpp
  src/movietv_servers.cpp
  src/movietv_show.cpp
  src/movietv_stack.cpp
  src/movietv_store.cpp
  src/movietv_stream.cpp
  src/movietv_subtitles.cpp
  src/movietv_udp.cpp
  src/menu.cpp
  src/menu_adjust.cpp
  src/menu_app_lock.cpp
  src/menu_browser.cpp
  src/menu_command.cpp
  src/menu_relay.cpp
  src/menu_relay_info.cpp
  src/menu_relay_search.cpp
  src/menu_relay_dialog.cpp
  src/menu_relay_settings.cpp
  src/menu_relay_sources.cpp
  src/menu_sponsorblock.cpp
  src/menu_depth.cpp
  src/menu_grab.cpp
  src/menu_controls.cpp
  src/menu_gestures.cpp
  src/menu_delete.cpp
  src/menu_feel.cpp
  src/menu_finish.cpp
  src/menu_focus.cpp
  src/menu_hints.cpp
  src/menu_icons.cpp
  src/menu_input.cpp
  src/menu_layout.cpp
  src/menu_sources.cpp
  src/menu_library.cpp
  src/menu_list_parts.cpp
  src/menu_network.cpp
  src/menu_offline.cpp
  src/menu_parts.cpp
  src/menu_sidebar_editor.cpp
  src/menu_player.cpp
  src/menu_player_tools.cpp
  src/menu_info.cpp
  src/menu_info_details.cpp
  src/menu_info_movie.cpp
  src/menu_info_overview.cpp
  src/menu_movietv_info.cpp
  src/menu_presets.cpp
  src/menu_rating.cpp
  src/menu_redraw.cpp
  src/menu_services.cpp
  src/menu_scripts.cpp
  src/menu_search.cpp
  src/menu_server_settings.cpp
  src/menu_settings.cpp
  src/menu_movietv.cpp
  src/menu_movietv_filters.cpp
  src/menu_movietv_home.cpp
  src/menu_movietv_library.cpp
  src/menu_movietv_login.cpp
  src/menu_movietv_login_dialog.cpp
  src/menu_movietv_people.cpp
  src/menu_movietv_search.cpp
  src/menu_movietv_settings.cpp
  src/menu_movietv_show.cpp
  src/menu_movietv_title.cpp
  src/menu_setup.cpp
  src/menu_setup_controls.cpp
  src/menu_setup_media.cpp
  src/menu_setup_folders.cpp
  src/menu_setup_network.cpp
  src/menu_stash_covers.cpp
  src/menu_video_settings.cpp
  src/menu_widgets.cpp
  src/menu_whats_new.cpp
  src/mirror_window.cpp
  src/menu_stash.cpp
  src/menu_stash_browse.cpp
  src/menu_stash_draw.cpp
  src/menu_stash_home.cpp
  src/menu_stash_lists.cpp
  src/menu_stash_scene.cpp
  src/menu_stash_performers.cpp
  src/menu_stash_preview.cpp
  src/menu_stash_scenes.cpp
  src/menu_stash_filters.cpp
  src/menu_stash_results.cpp
  src/menu_stash_settings.cpp
  src/menu_stash_options.cpp
  src/menu_stash_folders.cpp
  src/menu_stash_studios.cpp
  src/motion.cpp
  src/mpv_gl_context.cpp
  src/notices.cpp
  src/offline.cpp
  src/offscreen_pass.cpp
  src/opensubtitles.cpp
  src/options.cpp
  src/oshash.cpp
  src/range_fingerprint.cpp
  src/paired_controllers.cpp
  src/panel_fades.cpp
  src/skip_prompt.cpp
  src/performance_readout.cpp
  src/photo_preloader.cpp
  src/picture_drag.cpp
  src/value_stick.cpp
  src/viewpoint_stick.cpp
  src/pipelines.cpp
  src/places.cpp
  src/sidebar_preferences.cpp
  src/pointer_filter.cpp
  src/playback_reporter.cpp
  src/playback_session.cpp
  src/segment_skip.cpp
  src/sponsorblock.cpp
  src/presets.cpp
  src/preview_pace.cpp
  src/quality.cpp
  src/refresh_rate.cpp
  src/steamvr_app.cpp
  src/smb_discovery.cpp
  src/mdns.cpp
  src/pixel_path.cpp
  src/read_ahead.cpp
  src/release_update.cpp
  src/remote.cpp
  src/remote_avio.cpp
  src/remote_connection.cpp
  src/removable_drives.cpp
  src/room_light.cpp
  src/room_seats.cpp
  src/run_log.cpp
  src/running_video.cpp
  src/scene_geometry.cpp
  src/scene_renderer.cpp
  src/scene_renderer_bg.cpp
  src/scene_renderer_room.cpp
  src/screen_control.cpp
  src/script_player.cpp
  src/see_through.cpp
  src/seek_preview.cpp
  src/server_preview.cpp
  src/stream_policy.cpp
  src/stream_bitrate.cpp
  src/stream_provider.cpp
  src/stream_stops.cpp
  src/stream_subtitles.cpp
  src/stream_switch.cpp
  src/setting_commands.cpp
  src/settings.cpp
  src/intro_audio.cpp
  src/setup_input.cpp
  src/setup_intro.cpp
  src/setup_placement.cpp
  src/setup_places.cpp
  src/sftp.cpp
  src/smb.cpp
  src/sound.cpp
  src/spatial_acoustics.cpp
  src/spatial_output.cpp
  src/spatial_renderer.cpp
  src/spatial_room.cpp
  src/sqlite_util.cpp
  src/stash_commands.cpp
  src/stash.cpp
  src/stash_catalog.cpp
  src/stash_diagnostic.cpp
  src/stash_similarity.cpp
  src/stash_client.cpp
  src/stash_server.cpp
  src/stash_delete.cpp
  src/stash_folders.cpp
  src/server_http.cpp
  src/stash_http.cpp
  src/image_cache.cpp
  src/stash_outbox.cpp
  src/stash_preview.cpp
  src/stash_query.cpp
  src/stash_settings.cpp
  src/stash_store.cpp
  src/stash_stream.cpp
  src/stash_sync.cpp
  src/stash_text.cpp
  src/stash_worker.cpp
  src/stash_write_back.cpp
  src/stereo_correction.cpp
  src/stick_seek.cpp
  src/strings.cpp
  src/strings_de.cpp
  src/strings_es.cpp
  src/strings_pt_br.cpp
  src/strings_fr.cpp
  src/strings_zh_cn.cpp
  src/strings_ja.cpp
  src/subtitle_overlay.cpp
  src/subtitle_picture.cpp
  src/picture_subtitles.cpp
  src/subtitles.cpp
  src/thread_priority.cpp
  src/thumbnailer.cpp
  src/tile_grid.cpp
  src/uploader.cpp
  src/video_format.cpp
  src/video_memory.cpp
  src/video_texture.cpp
  src/vr_space.cpp
  src/whats_new.cpp
)

# The library's schema, built in from the file the importer reads too.
set(LIBRARY_SCHEMA_SQL ${CMAKE_CURRENT_SOURCE_DIR}/src/library_schema.sql)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${LIBRARY_SCHEMA_SQL})
file(READ ${LIBRARY_SCHEMA_SQL} LIBRARY_SCHEMA)
configure_file(src/library_schema.h.in generated/library_schema.h @ONLY)
target_include_directories(videoframevr PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/generated)
option(VIDEOFRAMEVR_SPATIAL_AUDIO "Build with Steam Audio and the spatial libmpv callback" OFF)
if(VIDEOFRAMEVR_SPATIAL_AUDIO)
  find_path(STEAM_AUDIO_INCLUDE_DIR phonon.h REQUIRED)
  find_library(STEAM_AUDIO_LIBRARY phonon REQUIRED)
  find_program(PYTHON_PROGRAM python3 REQUIRED)
  target_compile_definitions(videoframevr PRIVATE HAVE_STEAM_AUDIO)
  target_include_directories(videoframevr SYSTEM PRIVATE "${STEAM_AUDIO_INCLUDE_DIR}")
  target_link_libraries(videoframevr PRIVATE "${STEAM_AUDIO_LIBRARY}")
  # Already present for FFmpeg and mpv in the release runtime.
  pkg_check_modules(INTRO_AUDIO REQUIRED IMPORTED_TARGET opus libpulse)
  set(score "${CMAKE_CURRENT_SOURCE_DIR}/packaging/welcome.score")
  set_source_files_properties(src/intro_audio.cpp PROPERTIES
    OBJECT_DEPENDS "${score}" COMPILE_DEFINITIONS "INTRO_SCORE=\"${score}\"")
  target_link_libraries(videoframevr PRIVATE PkgConfig::INTRO_AUDIO)
  set(acoustic_bake "${CMAKE_CURRENT_SOURCE_DIR}/packaging/rooms/acoustics.py")
  set(acoustic_data "${CMAKE_CURRENT_BINARY_DIR}/generated/acoustic_seats.inc")
  file(GLOB acoustic_rooms CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/packaging/rooms/*.room")
  add_custom_command(OUTPUT "${acoustic_data}"
    COMMAND "${PYTHON_PROGRAM}" -B "${acoustic_bake}" "${acoustic_data}" ${acoustic_rooms}
    DEPENDS "${acoustic_bake}" packaging/rooms/visibility.py ${acoustic_rooms} VERBATIM)
  set_source_files_properties(src/spatial_acoustics.cpp PROPERTIES OBJECT_DEPENDS "${acoustic_data}")
endif()
target_include_directories(videoframevr SYSTEM PRIVATE ${CGLTF_INCLUDE_DIR})

# The LTC lookup tables (packaging/ltc/README.md), checked and built in:
# each file's 64 x 64 RGBA half floats after its 128-byte DDS header.
set(LTC_TABLES_HEADER "// Made by CMake from packaging/ltc/ltc_1.dds and ltc_2.dds.\n#pragma once\n")
foreach(table IN ITEMS
    1:6aa389c6c0403a408cf6bb23dcdc543ad3e97f0fdc49e60f034b6a85682ee18d
    2:2ff4f03b10d73e25985216d73a58aa57375f0c775dee0e1bde075d44e2b07200)
  string(REPLACE ":" ";" parts ${table})
  list(GET parts 0 index)
  list(GET parts 1 expected)
  set(file ${CMAKE_CURRENT_SOURCE_DIR}/packaging/ltc/ltc_${index}.dds)
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${file})
  file(SHA256 ${file} hash)
  if(NOT hash STREQUAL expected)
    message(FATAL_ERROR "${file} is not the pinned LTC table (SHA-256 ${hash})")
  endif()
  file(READ ${file} hex OFFSET 128 HEX)
  string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," bytes "${hex}")
  string(APPEND LTC_TABLES_HEADER
         "alignas(8) static const unsigned char kLtcTable${index}[] = {${bytes}};\n")
endforeach()
file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/ltc_tables.h.new "${LTC_TABLES_HEADER}")
configure_file(${CMAKE_CURRENT_BINARY_DIR}/ltc_tables.h.new generated/ltc_tables.h COPYONLY)

# The scene's shaders, compiled to SPIR-V and built in as headers
# (generated/shaders/<name>.h, symbol kSpirv_<name>). glslangValidator runs on
# the build host.
find_program(GLSLANG_VALIDATOR glslangValidator)
if(NOT GLSLANG_VALIDATOR)
  message(FATAL_ERROR "glslangValidator not found: install glslang "
                      "(Ubuntu: glslang-tools, Arch and SteamOS: glslang)")
endif()
set(SHADER_DIR ${CMAKE_CURRENT_SOURCE_DIR}/shaders)
set(SHADER_OUT ${CMAKE_CURRENT_BINARY_DIR}/generated/shaders)
file(MAKE_DIRECTORY ${SHADER_OUT})
# Each command writes a depfile naming the .glsl files it included (with its
# defines), so a change to one rebuilds only the stages that use it.
set(SHADER_HEADERS)
foreach(shader IN ITEMS
    fullscreen.vert
    foveation.frag
    key_distance.frag
    key_reach.frag
    depth_patch.frag
    direct_mip.frag
    bars_probe.frag
    hdr_peak_reduce.frag
    sky.frag
    room_average.frag
    room_clear.frag
    room.vert
    station.vert
    station.frag
    station_sky.vert
    station_sky.frag
    room.frag
    hills.vert
    hills.frag
    lodge.vert
    lodge.frag
    lodge_night.vert
    lodge_night.frag
    hills_night.vert
    hills_night.frag
    treehouse.vert
    treehouse.frag
    snowfall.vert
    snowfall.frag
    surround.vert
    background.vert
    background.frag
    aurora.frag
    afterglow.vert
    afterglow.frag
    afterglow_horizon.frag
    afterglow_stars.vert
    afterglow_stars.frag
    constellation.vert
    constellation.frag
    afterglow_light.vert
    afterglow_light.frag
    afterglow_pool.frag
    glow_down.frag
    glow_ease.frag
    light_blur.frag
    ltc_light.frag
    surround.frag
    screen.vert
    screen.frag
    panel.vert
    panel.frag
    pointer.vert
    pointer.frag
    preview.vert
    preview.frag
    controller.vert
    controller.frag)
  string(MAKE_C_IDENTIFIER ${shader} symbol)
  set(header ${SHADER_OUT}/${shader}.h)
  add_custom_command(
    OUTPUT ${header}
    COMMAND ${GLSLANG_VALIDATOR} -V --target-env vulkan1.2 --vn kSpirv_${symbol}
            -o ${header} --depfile ${header}.d ${SHADER_DIR}/${shader}
    DEPENDS ${SHADER_DIR}/${shader}
    DEPFILE ${header}.d
    COMMENT "Compiling shader ${shader}"
    VERBATIM)
  list(APPEND SHADER_HEADERS ${header})
endforeach()
# The video shaders again as variants (name:shader:defines, defines joined
# by +): the screen with sharpening, for Q10C decoder frames (Pipelines,
# DirectDepth, BarsProbe, DirectVideo's stills; the colour key's distances
# too), Q08C ones' depth patch (DirectDepth), bars probe (BarsProbe) and
# the surround with the colour key (Pipelines); and separate fragment size
# built-ins for density maps and shading rate attachments (Pipelines). The
# other variants of surround.frag and screen.frag are specialization
# constants (Pipelines).
foreach(variant
    screen_sharpen:screen.frag:SHARPEN
    surround_tp10:surround.frag:TP10
    surround_colour_key:surround.frag:COLOUR_KEY
    surround_colour_key_tp10:surround.frag:COLOUR_KEY+TP10
    key_distance_tp10:key_distance.frag:TP10
    screen_tp10:screen.frag:TP10
    screen_hdr:screen.frag:HDR
    screen_sharpen_hdr:screen.frag:SHARPEN+HDR
    screen_tp10_hdr:screen.frag:TP10+HDR
    screen_tp10_sharp:screen.frag:TP10+SHARPEN
    screen_tp10_sharp_hdr:screen.frag:TP10+SHARPEN+HDR
    screen_mip:screen.frag:DIRECT_MIP
    screen_mip_hdr:screen.frag:DIRECT_MIP+HDR
    screen_mip_tp10:screen.frag:DIRECT_MIP+TP10
    screen_mip_tp10_hdr:screen.frag:DIRECT_MIP+TP10+HDR
    screen_mip_tp10_sharp:screen.frag:DIRECT_MIP+TP10+SHARPEN
    screen_mip_tp10_sharp_hdr:screen.frag:DIRECT_MIP+TP10+SHARPEN+HDR
    screen_mip_sharp:screen.frag:DIRECT_MIP+SHARPEN
    screen_mip_sharp_hdr:screen.frag:DIRECT_MIP+HDR+SHARPEN
    direct_mip_tp10:direct_mip.frag:TP10
    direct_mip_ycbcr:direct_mip.frag:YCBCR
    direct_mip_hdr:direct_mip.frag:HDR
    direct_mip_tp10_hdr:direct_mip.frag:TP10+HDR
    surround_hdr:surround.frag:HDR
    surround_tp10_hdr:surround.frag:TP10+HDR
    depth_patch_tp10:depth_patch.frag:TP10
    depth_thumb_tp10:depth_patch.frag:TP10+THUMBNAIL
    depth_patch_ycbcr:depth_patch.frag:YCBCR
    depth_focus_ycbcr:depth_patch.frag:YCBCR+FOCUS
    lodge_night_fdm:lodge_night.frag:FRAGMENT_SIZE
    lodge_night_fsr:lodge_night.frag:FRAGMENT_SIZE+ATTACHMENT_RATE
    depth_patch_hdr:depth_patch.frag:HDR
    depth_patch_tp10_hdr:depth_patch.frag:TP10+HDR
    bars_probe_tp10:bars_probe.frag:TP10
    bars_probe_ycbcr:bars_probe.frag:YCBCR
    hdr_peak:hdr_peak.frag:HDR
    hdr_peak_tp10:hdr_peak.frag:HDR+TP10
    still_tp10:still.frag:TP10
    aurora_fdm:aurora.frag:FRAGMENT_SIZE
    aurora_fsr:aurora.frag:FRAGMENT_SIZE+ATTACHMENT_RATE
    foveation_fsr:foveation.frag:ATTACHMENT_RATE)
  string(REPLACE ":" ";" parts ${variant})
  list(GET parts 0 name)
  list(GET parts 1 shader)
  list(GET parts 2 defines)
  string(REPLACE "+" ";" defines ${defines})
  list(TRANSFORM defines PREPEND -D OUTPUT_VARIABLE define_args)
  set(header ${SHADER_OUT}/${name}.frag.h)
  add_custom_command(
    OUTPUT ${header}
    COMMAND ${GLSLANG_VALIDATOR} -V --target-env vulkan1.2 ${define_args} --vn kSpirv_${name}_frag
            -o ${header} --depfile ${header}.d ${SHADER_DIR}/${shader}
    DEPENDS ${SHADER_DIR}/${shader}
    DEPFILE ${header}.d
    COMMENT "Compiling shader ${shader} as ${name}"
    VERBATIM)
  list(APPEND SHADER_HEADERS ${header})
endforeach()
add_custom_target(scene_shaders DEPENDS ${SHADER_HEADERS})
add_dependencies(videoframevr scene_shaders)
target_sources(videoframevr PRIVATE ${SHADER_HEADERS})

# The version shown (--version, the log): the one packaging/release/release.py
# passes in the environment with the commit (a release's tag, or a dev or
# local build's "dev-<time>-<commit>"/"local-<time>-<commit>"), else this
# version marked as a development build.
set(VIDEOFRAMEVR_VERSION_TEXT "$ENV{VIDEOFRAMEVR_RELEASE_VERSION}")
# The public verifier is supplied independently of the downloaded release.
set(relay_key "$ENV{RELAY_UPDATE_KEY}")
if(NOT relay_key STREQUAL "")
  string(LENGTH "${relay_key}" key_length)
  if(NOT key_length EQUAL 64 OR NOT relay_key MATCHES "^[0-9a-f]+$" OR relay_key MATCHES "^0+$")
    message(FATAL_ERROR "RELAY_UPDATE_KEY must be a 32-byte Ed25519 public key in lowercase hex")
  endif()
  set_source_files_properties(src/relay_release.cpp PROPERTIES COMPILE_DEFINITIONS "RELAY_UPDATE_KEY=\"${relay_key}\"")
endif()
string(REGEX REPLACE "^v" "" VIDEOFRAMEVR_VERSION_TEXT "${VIDEOFRAMEVR_VERSION_TEXT}")
set(VIDEOFRAMEVR_RELEASE_TEXT "${VIDEOFRAMEVR_VERSION_TEXT}")
if(VIDEOFRAMEVR_VERSION_TEXT STREQUAL "")
  set(VIDEOFRAMEVR_VERSION_TEXT "${PROJECT_VERSION}-dev")
endif()
# Any build but a release's plain "0.2.0" (devVersion() in src/whats_new.h)
# can take the menu's feel from a file (src/menu_feel.h); a release can't.
if(NOT VIDEOFRAMEVR_VERSION_TEXT MATCHES "^[0-9]+\\.[0-9]+\\.[0-9]+$")
  target_compile_definitions(videoframevr PRIVATE VIDEOFRAMEVR_DEV_BUILD)
endif()

# The release notes, built in for What's new (src/whats_new.h). A release
# build's (a plain "0.2.0" version) must be well-formed and have its
# version's notes; any other build's are accepted as they are.
include(cmake/changelog.cmake)
set(CHANGELOG_FILE ${CMAKE_CURRENT_SOURCE_DIR}/CHANGELOG.md)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${CHANGELOG_FILE})
check_changelog(${CHANGELOG_FILE} "${VIDEOFRAMEVR_RELEASE_TEXT}")
file(READ ${CHANGELOG_FILE} CHANGELOG)
configure_file(src/changelog.h.in generated/changelog.h @ONLY)
target_compile_definitions(videoframevr PRIVATE GL_GLEXT_PROTOTYPES
                                                VIDEOFRAMEVR_VERSION="${VIDEOFRAMEVR_VERSION_TEXT}"
                                                VIDEOFRAMEVR_COMMIT="$ENV{VIDEOFRAMEVR_RELEASE_COMMIT}")
# OpenXR structs are initialized as {XR_TYPE_...}, leaving the rest zeroed on purpose.
# An enum value left out of a switch without default: (a command's name) stops the build.
target_compile_options(videoframevr PRIVATE -Wall -Wextra -Wno-missing-field-initializers -Werror=switch)
set(RELAY_PAIRING_LIBRARY "$ENV{RELAY_PAIRING_LIBRARY}")
if(NOT RELAY_PAIRING_LIBRARY)
  find_program(CARGO cargo REQUIRED)
  set(RELAY_PAIRING_LIBRARY "${CMAKE_CURRENT_BINARY_DIR}/pairing/release/librelay_pairing.a")
  add_custom_command(OUTPUT "${RELAY_PAIRING_LIBRARY}"
    COMMAND "${CARGO}" build --release --locked -j 2 --target-dir "${CMAKE_CURRENT_BINARY_DIR}/pairing"
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/pairing"
    DEPENDS pairing/src/lib.rs pairing/Cargo.toml pairing/Cargo.lock pairing/rust-toolchain.toml
    VERBATIM)
  add_custom_target(relay_pairing DEPENDS "${RELAY_PAIRING_LIBRARY}")
  add_dependencies(videoframevr relay_pairing)
endif()
target_link_libraries(videoframevr PRIVATE
  PkgConfig::RELAY_TLS "${RELAY_PAIRING_LIBRARY}"
  PkgConfig::OPENXR
  PkgConfig::MPV
  PkgConfig::GLFW
  PkgConfig::PANGOCAIRO
  PkgConfig::CURL
  PkgConfig::CRYPTO
  PkgConfig::ZLIB
  PkgConfig::ZSTD
  PkgConfig::PIXBUF
  PkgConfig::GIO
  PkgConfig::FFMPEG
  PkgConfig::SQLITE
  PkgConfig::RSVG
  PkgConfig::SMB2
  PkgConfig::LIBSSH
  PkgConfig::UDFREAD
  PkgConfig::BLURAY
  nlohmann_json::nlohmann_json
  Threads::Threads
  ${CMAKE_DL_LIBS}
  OpenGL::OpenGL
  OpenGL::EGL
  Vulkan::Vulkan
)

# Installation (also what the AppImage is made from): the program, a menu
# entry and its icon.
include(GNUInstallDirs)
install(TARGETS videoframevr RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES packaging/videoframevr.desktop
        DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
install(FILES packaging/videoframevr.svg
        DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps)
foreach(size IN ITEMS 16 24 32 48 64 128 256 512)
  install(FILES packaging/steam/icon-${size}.png
          DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/${size}x${size}/apps
          RENAME videoframevr.png)
endforeach()
install(FILES
        packaging/steam/cover.png
        packaging/steam/wide.png
        packaging/steam/hero.png
        packaging/steam/logo.png
        packaging/steam/icon-32.png
        packaging/steam/icon-256.png
        packaging/steam/icon-512.png
        DESTINATION ${CMAKE_INSTALL_DATADIR}/videoframevr/steam)
