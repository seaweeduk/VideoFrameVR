# The Frame's V4L2 decoder

The Steam Frame build decodes H.264, HEVC and, where supported, AV1 on the headset's
Iris decoder through FFmpeg's V4L2 decoders (`h264_v4l2m2m`, `hevc_v4l2m2m`,
`av1_v4l2m2m`). FFmpeg's own
version of them copies every frame to the CPU and has no working seek, so the
Frame build replaces it with the files in `libavcodec/` here. `vp9_v4l2m2m` is
built too, but the app decodes VP9 in software.

The release recipe (`packaging/release/build-sdk.sh`) copies them over the files
of the same name in official FFmpeg 9.1, then applies `../ffmpeg-v4l2.patch`.
That patch adds the extra files to FFmpeg's build and refuses to map Qualcomm
compressed frames to the CPU. Nothing else in FFmpeg is changed, and the desktop
build uses FFmpeg unmodified.

## Where the code comes from

- FFmpeg's V4L2 decoder, LGPL-2.1-or-later.
- John Cox's rewrite of it in [rpi-ffmpeg](https://github.com/jc-kynesim/rpi-ffmpeg),
  commit `d0fe46c27ff128e6263ceb3251cbc9d0ed3d3932` (July 2024, FFmpeg 7.0), also
  LGPL-2.1-or-later. It hands decoded frames out as DMA-BUFs (DRM PRIME), tracks
  timestamps through the decoder and handles flushes and resolution changes.
  `weak_link.[ch]`, `v4l2_req_dmabufs.[ch]` and `v4l2_req_utils.h` are his under
  the MIT licence in each file.
- This project's changes for the Frame, GPL-3.0-or-later, listed below. With
  them the Frame's FFmpeg is GPL-3.0-or-later as a whole.

Until November 2026 the build used the rpi-ffmpeg source tree with those changes
as seven patches. The files here are that code, updated for FFmpeg 9.1.

## What this project changed

All of it works around the Frame's `iris_driver` or fits the decoder to this app.

- **Iris fixes.** The known coded size is set before input buffers are
  allocated. An empty buffer marked as an error is a damaged frame, not the end
  of the stream. Before SteamOS 0.5.10, Iris sends no end-of-stream event, so
  there the last buffer alone is the end. A failed allocation is reported as
  such. A session that failed keeps returning its error, so the caller can decode
  in software instead of taking it for the end of the stream.
- **Decoding only.** What only FFmpeg's V4L2 encoders called is left out. The Frame
  build turns those encoders off.
- **Compressed capture.** `capture_ubwc` asks for Qualcomm's compressed layouts,
  Q08C for 8-bit and Q10C for 10-bit HEVC and AV1, and describes them as NV12
  or P010 with the Qualcomm DRM modifier. 10-bit always uses Q10C. Linear
  NV12 is used instead of Q08C when an SPS crop would change the compressed layout.
- **Capture pool.** `capture_spare` sizes the pool as the driver's own minimum
  plus the caller's spare frames, instead of a fixed count.
- **AV1.** Start each temporal unit with a delimiter. If the container supplies
  just a sequence header and the packet has its own, send only the packet's
  header. Conflicting headers can cost the first group of pictures.
- **Colours and pixel shape.** They come from the stream's own headers and stay
  with the packet they arrived in, so a change midway shows on the right picture.
  What the headers leave out comes from the container, as in FFmpeg's software
  decoders. V4L2 can't express every combination (it has no HLG or Display P3),
  and Iris always reports square pixels.
- **Seeks.** A seek keeps the session. For H.264 and HEVC it stops the decoder, discards
  old pictures up to the last one and starts it again, without restarting either
  queue. If an HEVC seek starts at a clean random access picture, the
  decoder skips its RASL slices: they can reference pictures before the seek.
  With H.264 the decoder still needs the packets in decode order, but pictures
  with timestamps before the initial keyframe are discarded. This also applies
  when a fresh decoder starts at an open GOP. Later groups of pictures play
  normally. `drain_seek_status` tells the caller
  whether the restart worked or the decoder must be reopened.
  H.264 whose pictures leave in decoding order (`pic_order_cnt_type` 2, usual
  without B-frames) isn't stopped, because the decoder may not recover from it.
  Neither is AV1. The new packets follow the old ones instead, and the old pictures
  are discarded as they come out. mpv allows for more empty buffers until the next
  picture, as the old packets' hidden pictures come out as well.
- **Skipped pictures.** `skip_frame` leaves out H.264 and HEVC pictures that no later
  picture needs, as in FFmpeg's software decoders.
- **Interrupt.** `av_v4l2_m2m_set_interrupted()` lets another thread wake a
  decoder that waits for its caller to return a capture buffer.

## Moving to a newer FFmpeg

1. Change the `ffmpeg` entry in `packaging/release/sources.json` and the source
   directory in `build-sdk.sh`, then build. Fix what no longer compiles. So far
   that has been renamed fields and headers.
2. Check what FFmpeg changed around the decoder, since its behaviour can change
   without these files changing. For 7.0 to 9.0.2 that was:
   - the MP4 reader adds a multilayer stream's other-layer parameter sets
     (MV-HEVC's second view) to the codec header, and FFmpeg's header parser
     reads them. `hevc_base_extradata()` is that parser reading the base layer
     only, so the crop and reorder checks see what they saw before. The
     header itself still goes to Iris with those sets in it;
   - `hevc_mp4toannexb` puts the header's parameter sets before a keyframe's own
     instead of after them.

   For 9.0.2 to 9.1, `hevc_mp4toannexb` leaves out a header parameter set that a
   keyframe already carries byte for byte, and takes a new header from a packet's
   side data. It keeps that header after a seek back unless the demuxer sends the
   earlier one again (MP4 does, FLV and mpv's cache don't). A header that
   arrives on a non-keyframe is kept, but its parameter sets are only sent from
   the next keyframe, so that packet goes without them. FFmpeg's own
   `v4l2_buffers.c` fixed a reference count these files don't have.
3. Compare FFmpeg's own `v4l2_*` files with the previous release for fixes worth
   taking.
4. Play the hardware checks on a headset before release. A build that compiles
   and links has not shown that seeks, large streams or Main 10 still work.
