// /////////////////////////////////////////////////////////////////////////

//
// Copyright (c) 2024, STEREOLABS.
//
// All rights reserved.
//
// THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
// "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
// LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR
// A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT
// OWNER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
// SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT
// LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
// DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
// THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
// (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
// OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
//
// /////////////////////////////////////////////////////////////////////////

#ifndef _GST_ZED_SRC_H_
#define _GST_ZED_SRC_H_

#include <gst/base/gstpushsrc.h>

#include "sl/Camera.hpp"

#include "common/gst-zed-unlock.hpp"

G_BEGIN_DECLS

#define GST_TYPE_ZED_SRC (gst_zedsrc_get_type())
#define GST_ZED_SRC(obj) (G_TYPE_CHECK_INSTANCE_CAST((obj), GST_TYPE_ZED_SRC, GstZedSrc))
#define GST_ZED_SRC_CLASS(klass)                                                                   \
    (G_TYPE_CHECK_CLASS_CAST((klass), GST_TYPE_ZED_SRC, GstZedSrcClass))
#define GST_IS_ZED_SRC(obj) (G_TYPE_CHECK_INSTANCE_TYPE((obj), GST_TYPE_ZED_SRC))
#define GST_IS_ZED_SRC_CLASS(obj) (G_TYPE_CHECK_CLASS_TYPE((klass), GST_TYPE_ZED_SRC))

typedef struct _GstZedSrc GstZedSrc;
typedef struct _GstZedSrcClass GstZedSrcClass;

struct _GstZedSrc {
    GstPushSrc base_zedsrc;

    // ZED camera object
    sl::Camera zed;

    gboolean is_started;   // grab started flag

    // ----> Properties
    gint camera_resolution;   // Camera resolution [enum]
    gint camera_fps;          // Camera FPS
    gint sdk_verbose;
    gint camera_image_flip;
    gint camera_id;
    gint64 camera_sn;
    GString *svo_file;
    GString *opencv_calibration_file;
    GString *stream_ip;
    gint stream_port;
    gint stream_type;
    gint resolved_stream_type;   // Actual stream type after auto-negotiation (-1 = not resolved)
    gboolean nv12_rectified;     // Rectified images in the NV12 zero-copy stream types
    gfloat depth_min_dist;
    gfloat depth_max_dist;
    gint depth_mode;   // Depth mode [enum]
    gint depth_precision;   // sl::DEPTH_PRECISION depth_precision
    gboolean allow_depth_cuda_graph;
    gint depth_compute_device;   // sl::DEPTH_COMPUTE_DEVICE depth_compute_device
    gboolean camera_disable_self_calib;
    gint depth_stabilization;
    gint coord_sys;
    gboolean roi;
    gint roi_x;
    gint roi_y;
    gint roi_w;
    gint roi_h;
    gboolean svo_real_time;
    gint sdk_gpu_id;
    GString *sdk_verbose_log_file;
    GString *optional_settings_path;
    gboolean sensors_required;
    gint imu_sampling_rate;   // sl::IMU_SAMPLING_RATE imu_sampling_rate
    gint imu_accel_range;     // sl::ACCELEROMETER_RANGE imu_accelerometer_range
    gint imu_gyro_range;      // sl::GYROSCOPE_RANGE imu_gyroscope_range
    gboolean enable_image_enhancement;
    gfloat open_timeout_sec;
    gfloat camera_recovery_timeout_sec;   // How long to wait for a restarting camera, 0: no wait
    gboolean async_grab_camera_recovery;
    gfloat grab_compute_capping_fps;
    gboolean enable_image_validity_check;
    gboolean async_image_retrieval;
    gint max_working_res_w;
    gint max_working_res_h;

    gint confidence_threshold;
    gint texture_confidence_threshold;
    gint measure3D_reference_frame;
    gboolean fill_mode;
    gboolean remove_saturated_areas;

    gboolean pos_tracking;
    gboolean camera_static;
    GString *area_file_path;
    gboolean enable_area_memory;
    gboolean enable_imu_fusion;
    gboolean enable_pose_smoothing;
    gboolean set_floor_as_origin;
    gboolean set_gravity_as_origin;
    gfloat depth_min_range;
    gfloat init_pose_x;
    gfloat init_pose_y;
    gfloat init_pose_z;
    gfloat init_orient_roll;
    gfloat init_orient_pitch;
    gfloat init_orient_yaw;
    gint pos_trk_mode;
    gint pos_trk_compute_pref;   // sl::COMPUTE_PREFERENCE compute_preference

    gboolean object_detection;
    guint od_instance_id;
    GString *od_custom_onnx_file;
    gint od_custom_onnx_dynamic_input_shape_w;
    gint od_custom_onnx_dynamic_input_shape_h;
    gboolean od_enable_tracking;                     // bool enable_tracking
    gboolean od_enable_segm_output;                  // bool enable_segmentation TODO
    gint od_detection_model;                         // sl::OBJECT_DETECTION_MODEL detection_model
    gfloat od_max_range;                             // float max_range
    gint od_filter_mode;                             // sl::OBJECT_FILTERING_MODE filtering_mode
    gfloat od_prediction_timeout_s;                  // float prediction_timeout_s
    gboolean od_allow_reduced_precision_inference;   // bool allow_reduced_precision_inference
    gfloat od_det_conf;               // [runtime] float detection_confidence_threshold
    gfloat od_person_conf;            // [runtime] std::map< OBJECT_CLASS, float >
                                      // object_class_detection_confidence_threshold
    gfloat od_vehicle_conf;           // [runtime] std::map< OBJECT_CLASS, float >
                                      // object_class_detection_confidence_threshold
    gfloat od_bag_conf;               // [runtime] std::map< OBJECT_CLASS, float >
                                      // object_class_detection_confidence_threshold
    gfloat od_animal_conf;            // [runtime] std::map< OBJECT_CLASS, float >
                                      // object_class_detection_confidence_threshold
    gfloat od_electronics_conf;       // [runtime] std::map< OBJECT_CLASS, float >
                                      // object_class_detection_confidence_threshold
    gfloat od_fruit_vegetable_conf;   // [runtime] std::map< OBJECT_CLASS, float >
                                      // object_class_detection_confidence_threshold
    gfloat od_sport_conf;             // [runtime] std::map< OBJECT_CLASS, float >
                                      // object_class_detection_confidence_threshold

    gboolean body_tracking;
    gboolean bt_enable_segm_output;   // bool enable_segmentation
    gint bt_model;                    // sl::BODY_TRACKING_MODEL detection_model
    gint bt_model_gen;                // sl::BODY_TRACKING_MODEL_GEN model_gen
    gint bt_format;                   // sl::BODY_FORMAT body_format
    gboolean bt_reduce_precision;     // bool allow_reduced_precision_inference
    gfloat bt_max_range;              // float max_range
    gint bt_kp_sel;                   // sl::BODY_KEYPOINTS_SELECTION body_selection
    gboolean bt_fitting;              // bool enable_body_fitting
    gboolean bt_enable_trk;           // bool enable_tracking
    gfloat bt_pred_timeout;           // float prediction_timeout_s
    gfloat bt_rt_det_conf;            // [runtime] float detection_confidence_threshold
    gint bt_rt_min_kp_thresh;         // [runtime] int minimum_keypoints_threshold
    gfloat bt_rt_skel_smoothing;      // [runtime] float skeleton_smoothing

    gint brightness;
    gint contrast;
    gint hue;
    gint saturation;
    gint sharpness;
    gint gamma;
    gint gain;
    gint exposure;
    gint exposureRange_min;
    gint exposureRange_max;
    gboolean aec_agc;
    gint aec_agc_roi_x;
    gint aec_agc_roi_y;
    gint aec_agc_roi_w;
    gint aec_agc_roi_h;
    gint aec_agc_roi_side;
    gboolean exposure_gain_updated;
    gint whitebalance_temperature;
    gboolean whitebalance_temperature_auto;
    gboolean led_status;
    // Color correction matrix: "" for the one of the camera, or 9 numbers. Protected by the object
    // lock, it can be changed while playing: ccm_updated asks the streaming thread to apply it
    GString *color_correction_matrix;
    gboolean ccm_updated;

    // SVO Recording (runtime)
    gboolean svo_rec_enable;
    GString *svo_rec_filename;
    gint svo_rec_compression;
    gboolean svo_rec_active;   // Internal state: is recording currently active
    // <---- Properties

    GstClockTime acq_start_time;
    guint32 last_frame_count;
    guint32 total_dropped_frames;
    guint64 buffer_index;   // Frame counter for buffer offset

    GstCaps *caps;
    guint out_framesize;
    GstClockTime capped_frame_duration;
    sl::Resolution retrieve_res;   // Size of the BGRA and depth images: the working resolution

    GstZedWait wait;   // What create() waits for, ended by unlock()

#ifdef SL_ENABLE_ADVANCED_CAPTURE_API
    // Raw NV12 buffers point into the camera capture buffers: the camera is only closed once the
    // ones still used downstream are released
    gint raw_buffers_in_use;
    gboolean close_pending;
    GMutex close_lock;
#endif

#if defined(SL_ENABLE_ADVANCED_CAPTURE_API) && defined(HAVE_NVBUFSURFTRANSFORM)
    // Reusable destination surfaces for NV12 stereo side-by-side composition, also used to hold
    // the copies of rectified NV12 frames (see nv12_rectified). Never destroyed while downstream
    // holds them (see gst_zedsrc_stereo_sbs_pool_acquire)
#define GST_ZEDSRC_STEREO_SBS_POOL_SIZE 4
    gpointer stereo_sbs_pool[GST_ZEDSRC_STEREO_SBS_POOL_SIZE];
    gint stereo_sbs_pool_in_use[GST_ZEDSRC_STEREO_SBS_POOL_SIZE];
    guint stereo_sbs_release_count;   // Incremented under wait.lock when downstream releases one
    guint32 stereo_sbs_pool_width;
    guint32 stereo_sbs_pool_height;
    gint stereo_sbs_pool_gpu_id;
    gint stereo_sbs_pool_mem_type;
    gint stereo_sbs_pool_layout;
    gint stereo_sbs_pool_color_format;
#endif
};

struct _GstZedSrcClass {
    GstPushSrcClass base_zedsrc_class;
};

G_GNUC_INTERNAL GType gst_zedsrc_get_type(void);

G_END_DECLS

#endif
