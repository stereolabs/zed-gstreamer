LATEST CHANGES
==============

ZED SDK v5.6
--------------
- Add support for the ZED SDK v5.6 features. They are available when building with ZED SDK v5.6 or newer;
  older ZED SDK v5 versions are still supported, without them.
- Add the `NEURAL_MAX` depth mode to the `depth-mode` property of `zedsrc`: the most accurate NEURAL depth, for
  high-end GPUs such as Jetson AGX Thor or for SVO processing. `depth-precision=INT8` now applies to the `NEURAL_LIGHT`,
  `NEURAL`, `NEURAL_PLUS` and `NEURAL_MAX` depth modes
- Add new property `depth-compute-device` to `zedsrc` (experimental) to run the `NEURAL_LIGHT` depth on the DLA or the
  PVA of a Jetson and leave the GPU to the application. Where the accelerator cannot be used, the depth runs on the GPU
  and a warning is posted on the bus. The DLA only runs `NEURAL_LIGHT`: another depth mode is reported as an error
- Add `PREFER_ACCELERATORS` (experimental) to the `positional-tracking-compute-preference` property of `zedsrc`: the
  GEN_3 positional tracking runs part of its work on the PVA of a Jetson, using less CPU
- Add new properties `imu-sampling-rate`, `imu-accelerometer-range` and `imu-gyroscope-range` to `zedsrc` and
  `zedxonesrc` to set the IMU of the ZED X family cameras (400 Hz, full-scale ranges, or no IMU at all with `OFF`).
  The ZED metadata reports the IMU as unavailable when the camera is opened without it
- Add new property `ctrl-color-correction-matrix` to `zedsrc` and `zedxonesrc` to apply your own color correction matrix
  on ZED X cameras, at start or while playing
- Fix starting `zedsrc` or `zedxonesrc` again after a start that failed once the camera was open (for example a missing
  area file): with ZED SDK v5.6 the camera could no longer be opened until the element was destroyed
- The warnings returned when the camera opens, such as the fallback of the depth to the GPU, are now posted on the bus,
  and the error message of a failed open explains the error, for example a missing AI model that could not be
  downloaded
- A fallback of the configuration while streaming is posted once on the bus
- The NV12 zero-copy stream types of `zedsrc` now report a clear error at start with a USB camera, which has no NV12
  zero-copy images, instead of failing at the first frame
- The error of a failed positional tracking start explains the error, for example an area file given while
  `enable-area-memory` is false, which the GEN_3 positional tracking rejects since ZED SDK v5.6
- Fix the descriptions of the `camera-fps` values of `zedsrc`: the GMSL2 cameras also run at 15 FPS, at every
  resolution, and at 30 and 60 FPS in `HD1200` and `SVGA`

ZED SDK v5.5
--------------
- Add support for the ZED SDK v5.5 features. They are available when building with ZED SDK v5.5 or newer;
  older ZED SDK v5 versions are still supported, without them.
- Add new property `nv12-rectified` to `zedsrc` to output rectified images with the NV12 zero-copy stream types
  (`stream-type` 6, 7 and 8) on Jetson. The ZED X HDR cameras are supported in this mode
- Add new property `depth-precision` to `zedsrc` to run the NEURAL depth in INT8
- Add new property `allow-depth-cuda-graph` to `zedsrc`
- Add new property `positional-tracking-compute-preference` to `zedsrc`
- Add new property `bt-model-gen` to `zedsrc` to select the body tracking network generation
- Add the `Custom RF-DETR-like Box Objects` and `Custom Box Objects (auto-detect)` models to the `od-detection-model`
  property of `zedsrc`
- Add the image timestamp and the center of exposure timestamp of each frame to the ZED metadata (`zedsrc` and `zedxonesrc`)
- Add `gst_buffer_copy_zed_src_meta()` to the `zedmeta` library
- Add the `HD1536`, `XVGA` and `TXGA` resolutions to `zedxonesrc` for the ZED X One HDR, which could not be opened
- `zedxonesrc` now skips the camera settings that the camera does not provide instead of failing to start
- Build `zedxonesrc` on JetPack 7 (L4T 38 and newer)
- Report a clear error when the raw NV12 zero-copy stream type is requested with a ZED X HDR or ZED X One HDR camera,
  which do not provide it. The `Auto` stream type of `zedxonesrc` uses BGRA with the ZED X One HDR
- Fix a crash when a raw NV12 zero-copy image is used after the pipeline is stopped: the camera is now closed once the
  last image still used downstream is released
- Fix `zeddatamux` attaching invalid metadata when the data buffer is received after the video buffer
- Fix `zeddatamux` input buffer leaks, output access after pushing downstream, and buffer overflows when frame sizes
  increase. Keep the existing copied-buffer matching behavior
- Accept reduced working resolutions and HDR frame sizes in the mux/demux pad templates
- Handle padded rows in odd-width 16-bit depth output from `zedsrc` and `zeddemux`
- Fix the end of an SVO file being reported as an error instead of the end of the stream with the BGRA and depth stream
  types of `zedsrc` and with `zedxonesrc`
- Fix `stream-type=-1` (Auto) selecting the NV12 zero-copy output with an SVO file or a stream as input, which failed at
  the first frame: Auto now selects BGRA, and the NV12 stream types report an error at start with such an input
- Fix `zedxonesrc` failing to start with an SVO file as input
- Fix `zedsrc` crashing with `max-working-res-w` / `max-working-res-h`: the BGRA and depth outputs now have the working
  resolution. The side by side stream type (`stream-type=5`) is now made of the same images as the left and right stream
  types (the side by side view of the ZED SDK is slightly smoothed)
- The GEN_3 positional tracking no longer forces the NEURAL depth mode when `depth-mode` is NONE (ZED SDK v5.2 or newer):
  it runs without depth, which uses much less GPU. Object detection and body tracking still enable the depth
- `zeddemux` outputs share the memory of the input buffer instead of copying the images (the depth is still converted).
  Fix a `GStreamer-CRITICAL` when an output fails to push
- `zedsrc` retrieves the BGRA and depth images straight into the output buffer instead of copying them: 24 to 35 % less
  CPU per frame with the BGRA stream types at HD1200 60 FPS on Jetson Orin
- Fix the NV12 stereo zero-copy stream type (`stream-type=7`) stopping after a few frames with a CUDA error 700
  (`an illegal memory access was encountered`) on Jetson Thor when the stream is encoded with `nvv4l2h264enc` behind
  `gst-zed-rtsp-launch` (GstRTSPServer), or more generally when downstream holds several frames.
  When all its NV12 buffers are in use downstream, `zedsrc` now waits for one to be released instead of allocating a
  temporary one, which the Jetson Thor encoder could still access after it was freed
- While the camera restarts (for example a ZED X or ZED X One reboot, or the recovery of a GMSL capture shared by
  several cameras), `zedsrc` and `zedxonesrc` now wait for it and resume the stream when it is back, with a warning on
  the bus meanwhile, instead of stopping the stream or sending the last image again. The new property
  `camera-recovery-timeout-sec` sets how long they wait before stopping the stream with an error: 10 seconds by default,
  0 to stop it at once. Stopping, pausing or flushing the pipeline during that wait, or while `zedsrc` waits for
  downstream to release a buffer, returns at once
- A CUDA error left by another element in the streaming thread no longer stops `zedsrc`
- Fix `zeddemux` stopping the whole stream when one of its outputs is not linked or has reached the end of the stream:
  the other outputs keep receiving frames. The stream now stops only when none of the outputs takes frames anymore, or
  on an error
- Fix `zeddatamux` dropping the video frames that arrive after the metadata of the next frame, which happened whenever
  the video branch runs behind the data branch (for example the scaled video of the README pipelines): up to 16
  metadata buffers now wait for their video frame, and up to 4 video frames for their metadata
- Fix `zeddatamux` producing no output after the pipeline is stopped and started again, or after a seek, when either
  input can arrive first
- Fix a data race in `zeddatamux` between its video and data inputs
- `zeddatamux` now ends its output when both inputs have ended instead of at the end of the first one, so that the
  video frames still queued at the end of the stream are output

ZED SDK v5.1
--------------
- Fix memleak on demux chain
- Added missing parameters for zedsrc and zedxonesrc elements:
- Fixed memory leaks from parameter parsing in zedsrc and zedxonesrc elements

2025-04-24
----------
- Fix build issues with SDK 5.0 EA on Jetson

2025-04-18
----------
- Add support for ZED SDK v5.0 EA

ZED SDK v4.2.5
--------------

- Add ZED SDK v4.1 compatibility
- Add support to `NEURAL_PLUS` depth mode
- Add runtime update of Gain and Exposure. Thx @ryanppeters
- Add new property `positional-tracking-mode` to select `GEN_1` and `GEN_2`
- Add new `zedxonesrc` element to get ZED X One color stream and control the camera
- The `zedxonesrc` element now uses the ZED SDK object `sl::CameraOne` instead of the `zedx-one-capture` library  
 * ZED X One images are now automatically rectified
 * ZED X One IMU data can be retrieved as image metadata
 * ZED X One 4K supports HDR mode

ZED SDK v4.0.8
--------------

* Compatible with ZED SDK v4.0.y
* Add support for ZED X and ZED X Mini cameras
* Update `camera-resolution` and `camera-fps` parameters to match the new options
* Add new `jetson` script folder
* `sdk-verbose` is now an integer [0,1000] parameter
* `depth-stabilization` is now an integer [0,100] parameter
* Add new property `od-detection-filter-mode`
* Add new property `od-conf-person`
* Add new property `od-conf-vehicle`
* Add new property `od-conf-bag`
* Add new property `od-conf-animal`
* Add new property `od-conf-electronics`
* Add new property `od-conf-fruit-vegetables`
* Add new property `od-conf-electronics`
* Add new property `od-conf-sport`
* Change `sensing-mode` to `fill-mode`
* Add new property `bt-allow-red-prec`
* Add new property `bt-body-fitting`
* Add new property `bt-body-tracking`
* Add new property `bt-confidence `
* Add new property `bt-detection-model`
* Add new property `bt-enabled`
* Add new property `bt-format`
* Add new property `bt-image-sync`
* Add new property `bt-max-range`
* Add new property `bt-min-keypoints`
* Add new property `bt-prediction-timeout-s`
* Add new property `bt-smoothing`
* Change `aec-agc` to `ctrl-aec-agc`
* Change `aec-agc-roi-h` to `ctrl-aec-agc-roi-h`
* Change `aec-agc-roi-side` to `ctrl-aec-agc-roi-side`
* Change `aec-agc-roi-w` to `ctrl-aec-agc-roi-w`
* Change `aec-agc-roi-x` to `ctrl-aec-agc-roi-x`
* Change `aec-agc-roi-y` to `ctrl-aec-agc-roi-y`
* Change `brightness` to `ctrl-brightness`
* Change `contrast` to `ctrl-contrast`
* Change `exposure` to `ctrl-exposure`
* Change `gain` to `ctrl-gain`
* Change `gamma` to `ctrl-gamma`
* Change `hue` to `ctrl-hue`
* Change `led-status` to `ctrl-led-status`
* Change `saturation` to `ctrl-saturation`
* Change `sharpness` to `ctrl-sharpness`
* Change `whitebalance-auto` to `ctrl-whitebalance-auto`
* Change `whitebalance-temperature` to `ctrl-whitebalance-temperature`

ZED SDK v3.8
-------------

- Add support for Region of Interest [Thx @ryanppeters]
  * Add `roi` parameter
  * Add `roi-x` parameter
  * Add `roi-y` parameter
  * Add `roi-w` parameter
  * Add `roi-h` parameter
- Add `set-gravity-as-origin` property [Thx @ryanppeters] 
- Add `od-prediction-timeout-s` property [Thx @ryanppeters]
- Add `od-allow-reduced-precision-inference` property [Thx @ryanppeters]
- Add new field `frame_id` to `GstZedSrcMeta`  in order to track the meta/buffer throughout the GStreamer pipeline (when working with source code) [Thx @ryanppeters]
- Add support for new Object Detection models in `od-detection-model` (Person Head and Person Head ACCURATE)

ZED SDK v3.7
-------------

- Fix issue with texture confidence threshold invalidating the depth map
- Add support for NEURAL depth mode

ZED SDK v3.5
-------------

- Add compatibility fix for ZED SDK v3.5
- Add support for new camera model "ZED 2i"
- Improve Depth Handling and new `zedsrc` parameters
- Depth mode has now a default value of NONE.
  To disable the depth elaboration it is also necessary to disable the positional tracking and the object detection, 
  so the values of the relative activation options have been set to false as default.
  The zedsrc element now starts without performing any depth elaboration with the default settings. 
- Add new object detection models:
  * GST_ZEDSRC_OD_MULTI_CLASS_BOX_MEDIUM
  * GST_ZEDSRC_OD_HUMAN_BODY_MEDIUM
- Add support for object subclasses
- New Positional Tracking parameters
  * area-file-path
  * enable-area-memory
  * enable-imu-fusion
  * enable-pos
  * set-floor-as-origine-smoothing
  * initial-world-transform-x
  * initial-world-transform-y
  * initial-world-transform-z
  * initial-world-transform-roll
  * initial-world-transform-pitch
  * initial-world-transform-yaw
- New Runtime parameters
  * confidence-threshold
  * sensing-mode
  * texture-confidence-threshold
  * measure3D-reference-frame  
- New Object Detection parameters
  * od-max-range
  * od-body-fitting
- Change parameters names in `zedsrc` to match the names in the ZED SDK:
  * resolution -> camera-resolution
  * framerate -> camera-fps
  * camera-is-static -> set-as-static
  * object-detection-image-sync -> od-image-sync
  * object-detection-tracking -> od-enable-tracking
  * object-detection-confidence -> od-confidence

ZED SDK v3.4
-------------

- Add compatibility fix for ZED SDK v3.4
- Add support for UINT16 Depth map

ZED SDK v3.3 (2020-11-27)
--------------------------

- Add compatibility fix for ZED SDK v3.3
- Add support for multiple OD class
- Add support for MULTICLASS ACCURATE

Release v0.1 (2020-08-24)
--------------------------

- ZED GStreamer package for Linux and Windows
- zedsrc: acquires camera color image and depth map and pushes them in a GStreamer pipeline.
- zedmeta: GStreamer library to define and handle the ZED metadata (Positional Tracking data, Sensors data, Detected Object data, Detected Skeletons data).
- zeddemux: receives a composite zedsrc stream (color left + color right data or color left + depth map + metadata), processes the eventual depth data and pushes them in two separated new streams named src_left and src_aux. A third source pad is created for metadata to be externally processed.
- zeddatamux: receive a video stream compatible with ZED caps and a ZED Data Stream generated by the zeddemux and adds metadata to the video stream. This is useful if metadata are removed by a filter that does not automatically propagate metadata
- zeddatacsvsink: example sink plugin that receives ZED metadata, extracts the Positional Tracking and the Sensors Data and save them in a CSV file.
- zedodoverlay: example transform filter plugin that receives ZED combined stream with metadata, extracts Object Detection information and draws the overlays on the oncoming filter
- RTSP Server: application for Linux that instantiates an RTSP server from a text launch pipeline "gst-launch" like.
