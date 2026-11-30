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

#include <gst/base/gstpushsrc.h>
#include <gst/gst.h>
#include <gst/video/video.h>
#include <math.h>
#include <unistd.h>

#ifdef SL_ENABLE_ADVANCED_CAPTURE_API
#include <gst/allocators/gstdmabuf.h>
#include <nvbufsurface.h>
#endif

// Defined before the element header, so that the waits it includes log in the element category
GST_DEBUG_CATEGORY_STATIC(gst_zedxonesrc_debug);
#define GST_CAT_DEFAULT gst_zedxonesrc_debug

#include "common/gst-zed-color-correction.hpp"
#include "gst-zed-meta/gstzedmeta.h"
#include "gstzedxonesrc.h"

#include <chrono>

// Features added after the oldest supported ZED SDK version are only built when available
#define GST_ZEDXONESRC_SDK_AT_LEAST(major, minor)                                                  \
    (ZED_SDK_MAJOR_VERSION > (major) ||                                                            \
     (ZED_SDK_MAJOR_VERSION == (major) && ZED_SDK_MINOR_VERSION >= (minor)))

/* prototypes */
static void gst_zedxonesrc_set_property(GObject *object, guint property_id, const GValue *value,
                                        GParamSpec *pspec);
static void gst_zedxonesrc_get_property(GObject *object, guint property_id, GValue *value,
                                        GParamSpec *pspec);
static void gst_zedxonesrc_dispose(GObject *object);
static void gst_zedxonesrc_finalize(GObject *object);

static gboolean gst_zedxonesrc_start(GstBaseSrc *src);
static gboolean gst_zedxonesrc_stop(GstBaseSrc *src);
static GstCaps *gst_zedxonesrc_get_caps(GstBaseSrc *src, GstCaps *filter);
static gboolean gst_zedxonesrc_set_caps(GstBaseSrc *src, GstCaps *caps);
static gboolean gst_zedxonesrc_negotiate(GstBaseSrc *src);
static gboolean gst_zedxonesrc_unlock(GstBaseSrc *src);
static gboolean gst_zedxonesrc_unlock_stop(GstBaseSrc *src);
static gboolean gst_zedxonesrc_query(GstBaseSrc *src, GstQuery *query);

static GstFlowReturn gst_zedxonesrc_fill(GstPushSrc *src, GstBuffer *buf);

#ifdef SL_ENABLE_ADVANCED_CAPTURE_API
static GstFlowReturn gst_zedxonesrc_create(GstPushSrc *src, GstBuffer **buf);
#endif

enum {
    PROP_0,
    PROP_CAM_RES,
    PROP_CAM_FPS,
    PROP_VERBOSE_LVL,
    PROP_TIMEOUT_SEC,
    PROP_CAM_ID,
    PROP_CAM_SN,
    PROP_SVO_FILE,
    PROP_STREAM_IP,
    PROP_STREAM_PORT,
    PROP_OPENCV_CALIB_FILE,
    PROP_IMAGE_FLIP,
    PROP_ENABLE_HDR,
    PROP_SVO_REC_ENABLE,
    PROP_SVO_REC_FILENAME,
    PROP_SVO_REC_COMPRESSION,
    PROP_SVO_REAL_TIME,
    PROP_COORD_UNIT,
    PROP_COORD_SYS,
    PROP_SDK_LOG_FILE,
    PROP_SETTINGS_PATH,
    PROP_ASYNC_RECOVERY,
    PROP_CAMERA_RECOVERY_TIMEOUT_SEC,
    PROP_SATURATION,
    PROP_SHARPNESS,
    PROP_GAMMA,
    PROP_AUTO_WB,
    PROP_WB_TEMP,
    PROP_AUTO_EXPOSURE,
    PROP_EXPOSURE,
    PROP_EXPOSURE_RANGE_MIN,
    PROP_EXPOSURE_RANGE_MAX,
    PROP_EXP_COMPENSATION,
    PROP_AUTO_ANALOG_GAIN,
    PROP_ANALOG_GAIN,
    PROP_ANALOG_GAIN_RANGE_MIN,
    PROP_ANALOG_GAIN_RANGE_MAX,
    PROP_AUTO_DIGITAL_GAIN,
    PROP_DIGITAL_GAIN,
    PROP_DIGITAL_GAIN_RANGE_MIN,
    PROP_DIGITAL_GAIN_RANGE_MAX,
    PROP_DENOISING,
    PROP_OUTPUT_RECTIFIED_IMAGE,
    PROP_STREAM_TYPE,
    PROP_COLOR_CORRECTION_MATRIX,
    PROP_IMU_SAMPLING_RATE,
    PROP_IMU_ACCEL_RANGE,
    PROP_IMU_GYRO_RANGE,
    N_PROPERTIES
};

typedef enum {
    GST_ZEDXONESRC_STREAM_AUTO =
        -1,   // Auto-negotiate: prefer NV12 zero-copy if downstream accepts
    GST_ZEDXONESRC_STREAM_IMAGE = 0,   // Single image (BGRA)
#ifdef SL_ENABLE_ADVANCED_CAPTURE_API
    GST_ZEDXONESRC_RAW_NV12 = 1,   // Zero-copy NV12 raw buffer
#endif
} GstZedXOneSrcStreamType;

typedef enum {
    GST_ZEDXONESRC_SVGA,      // 960 x 600
    GST_ZEDXONESRC_1080P,     // 1920 x 1080
    GST_ZEDXONESRC_1200P,     // 1920 x 1200
    GST_ZEDXONESRC_QHDPLUS,   // 3200x1800
    GST_ZEDXONESRC_4K,        // 3840 x 2160
    GST_ZEDXONESRC_HD1536,    // 1920 x 1536
    GST_ZEDXONESRC_XVGA,      // 960 x 768
    GST_ZEDXONESRC_TXGA       // 640 x 512
} GstZedXOneSrcRes;

typedef enum {
    GST_ZEDXONESRC_120FPS = 120,
    GST_ZEDXONESRC_60FPS = 60,
    GST_ZEDXONESRC_30FPS = 30,
    GST_ZEDXONESRC_15FPS = 15
} GstZedXOneSrcFPS;

// The values of the enums below match the ZED SDK ones (checked by the static_asserts)
typedef enum {
    GST_ZEDXONESRC_IMU_RATE_DEFAULT = 0,
    GST_ZEDXONESRC_IMU_RATE_200HZ = 1,
    GST_ZEDXONESRC_IMU_RATE_400HZ = 2,
    GST_ZEDXONESRC_IMU_RATE_OFF = 3
} GstZedXOneSrcImuSamplingRate;

typedef enum {
    GST_ZEDXONESRC_ACCEL_RANGE_DEFAULT = 0,
    GST_ZEDXONESRC_ACCEL_RANGE_3G = 1,
    GST_ZEDXONESRC_ACCEL_RANGE_6G = 2,
    GST_ZEDXONESRC_ACCEL_RANGE_12G = 3,
    GST_ZEDXONESRC_ACCEL_RANGE_24G = 4
} GstZedXOneSrcAccelRange;

typedef enum {
    GST_ZEDXONESRC_GYRO_RANGE_DEFAULT = 0,
    GST_ZEDXONESRC_GYRO_RANGE_250DPS = 1,
    GST_ZEDXONESRC_GYRO_RANGE_500DPS = 2,
    GST_ZEDXONESRC_GYRO_RANGE_1000DPS = 3,
    GST_ZEDXONESRC_GYRO_RANGE_2000DPS = 4
} GstZedXOneSrcGyroRange;

#if GST_ZEDXONESRC_SDK_AT_LEAST(5, 6)
static_assert(static_cast<int>(sl::IMU_SAMPLING_RATE::DEFAULT) == GST_ZEDXONESRC_IMU_RATE_DEFAULT &&
                  static_cast<int>(sl::IMU_SAMPLING_RATE::HZ_200) ==
                      GST_ZEDXONESRC_IMU_RATE_200HZ &&
                  static_cast<int>(sl::IMU_SAMPLING_RATE::HZ_400) ==
                      GST_ZEDXONESRC_IMU_RATE_400HZ &&
                  static_cast<int>(sl::IMU_SAMPLING_RATE::OFF) == GST_ZEDXONESRC_IMU_RATE_OFF,
              "GstZedXOneSrcImuSamplingRate does not match sl::IMU_SAMPLING_RATE");
static_assert(static_cast<int>(sl::ACCELEROMETER_RANGE::DEFAULT) ==
                      GST_ZEDXONESRC_ACCEL_RANGE_DEFAULT &&
                  static_cast<int>(sl::ACCELEROMETER_RANGE::G_3) == GST_ZEDXONESRC_ACCEL_RANGE_3G &&
                  static_cast<int>(sl::ACCELEROMETER_RANGE::G_6) == GST_ZEDXONESRC_ACCEL_RANGE_6G &&
                  static_cast<int>(sl::ACCELEROMETER_RANGE::G_12) ==
                      GST_ZEDXONESRC_ACCEL_RANGE_12G &&
                  static_cast<int>(sl::ACCELEROMETER_RANGE::G_24) == GST_ZEDXONESRC_ACCEL_RANGE_24G,
              "GstZedXOneSrcAccelRange does not match sl::ACCELEROMETER_RANGE");
static_assert(
    static_cast<int>(sl::GYROSCOPE_RANGE::DEFAULT) == GST_ZEDXONESRC_GYRO_RANGE_DEFAULT &&
        static_cast<int>(sl::GYROSCOPE_RANGE::DPS_250) == GST_ZEDXONESRC_GYRO_RANGE_250DPS &&
        static_cast<int>(sl::GYROSCOPE_RANGE::DPS_500) == GST_ZEDXONESRC_GYRO_RANGE_500DPS &&
        static_cast<int>(sl::GYROSCOPE_RANGE::DPS_1000) == GST_ZEDXONESRC_GYRO_RANGE_1000DPS &&
        static_cast<int>(sl::GYROSCOPE_RANGE::DPS_2000) == GST_ZEDXONESRC_GYRO_RANGE_2000DPS,
    "GstZedXOneSrcGyroRange does not match sl::GYROSCOPE_RANGE");
#endif

typedef enum {
    GST_ZEDXONESRC_UNIT_MILLIMETER = 0,
    GST_ZEDXONESRC_UNIT_CENTIMETER = 1,
    GST_ZEDXONESRC_UNIT_METER = 2,
    GST_ZEDXONESRC_UNIT_INCH = 3,
    GST_ZEDXONESRC_UNIT_FOOT = 4,
} GstZedXOneSrcUnit;

typedef enum {
    GST_ZEDXONESRC_COORD_IMAGE = 0,
    GST_ZEDXONESRC_COORD_LEFT_HANDED_Y_UP = 1,
    GST_ZEDXONESRC_COORD_RIGHT_HANDED_Y_UP = 2,
    GST_ZEDXONESRC_COORD_RIGHT_HANDED_Z_UP = 3,
    GST_ZEDXONESRC_COORD_LEFT_HANDED_Z_UP = 4,
    GST_ZEDXONESRC_COORD_RIGHT_HANDED_Z_UP_X_FWD = 5
} GstZedXOneSrcCoordSys;

//////////////// DEFAULT PARAMETERS
/////////////////////////////////////////////////////////////////////////////

#define DEFAULT_PROP_CAM_RES GST_ZEDXONESRC_1200P
#define DEFAULT_PROP_CAM_FPS GST_ZEDXONESRC_30FPS
#define DEFAULT_PROP_VERBOSE_LVL 1
#define DEFAULT_PROP_TIMEOUT_SEC 5.0f
#define DEFAULT_PROP_CAM_ID -1
#define DEFAULT_PROP_CAM_SN 0
#define DEFAULT_PROP_SVO_FILE ""
#define DEFAULT_PROP_STREAM_IP ""
#define DEFAULT_PROP_STREAM_PORT 30000
#define DEFAULT_PROP_CAM_FLIP FALSE
#define DEFAULT_PROP_ENABLE_HDR FALSE
#define DEFAULT_PROP_SVO_REAL_TIME FALSE
#define DEFAULT_PROP_COORD_UNIT GST_ZEDXONESRC_UNIT_MILLIMETER
#define DEFAULT_PROP_COORD_SYS GST_ZEDXONESRC_COORD_IMAGE
#define DEFAULT_PROP_SDK_LOG_FILE ""
#define DEFAULT_PROP_SETTINGS_PATH ""
#define DEFAULT_PROP_ASYNC_RECOVERY FALSE
#define DEFAULT_PROP_CAMERA_RECOVERY_TIMEOUT_SEC 10.0f
#define DEFAULT_PROP_OPENCV_CALIB_FILE ""
#define DEFAULT_PROP_SATURATION 4
#define DEFAULT_PROP_SHARPNESS 1
#define DEFAULT_PROP_GAMMA 2
#define DEFAULT_PROP_AUTO_WB TRUE
#define DEFAULT_PROP_WB_TEMP 4200
#define DEFAULT_PROP_AUTO_EXPOSURE TRUE
#define DEFAULT_PROP_EXPOSURE 10000
#define DEFAULT_PROP_EXPOSURE_RANGE_MIN 1024
#define DEFAULT_PROP_EXPOSURE_RANGE_MAX 66666

// Sensor minimum; bound only, defaults unchanged.
#define PROP_EXPOSURE_HW_MIN 28
#define DEFAULT_PROP_EXP_COMPENSATION 50
#define DEFAULT_PROP_AUTO_ANALOG_GAIN TRUE
#define DEFAULT_PROP_ANALOG_GAIN 30000
#define DEFAULT_PROP_ANALOG_GAIN_RANGE_MIN 1000
#define DEFAULT_PROP_ANALOG_GAIN_RANGE_MAX 30000
#define DEFAULT_PROP_AUTO_DIGITAL_GAIN TRUE
#define DEFAULT_PROP_DIGITAL_GAIN 3
#define DEFAULT_PROP_DIGITAL_GAIN_RANGE_MIN 1
#define DEFAULT_PROP_DIGITAL_GAIN_RANGE_MAX 256
#define DEFAULT_PROP_DENOISING 50
#define DEFAULT_PROP_COLOR_CORRECTION_MATRIX ""
#define DEFAULT_PROP_IMU_SAMPLING_RATE GST_ZEDXONESRC_IMU_RATE_DEFAULT
#define DEFAULT_PROP_IMU_ACCEL_RANGE GST_ZEDXONESRC_ACCEL_RANGE_DEFAULT
#define DEFAULT_PROP_IMU_GYRO_RANGE GST_ZEDXONESRC_GYRO_RANGE_DEFAULT
#define DEFAULT_PROP_OUTPUT_RECTIFIED_IMAGE TRUE
#define DEFAULT_PROP_STREAM_TYPE GST_ZEDXONESRC_STREAM_AUTO

// SVO RECORDING
#define DEFAULT_PROP_SVO_REC_ENABLE FALSE
#define DEFAULT_PROP_SVO_REC_FILENAME ""
#define DEFAULT_PROP_SVO_REC_COMPRESSION GST_ZEDXONESRC_SVO_COMPRESSION_H265
//////////////////////////////////////////////////////////////////////////////////////////////////////////////

typedef enum {
    GST_ZEDXONESRC_SVO_COMPRESSION_LOSSLESS = 0,
    GST_ZEDXONESRC_SVO_COMPRESSION_H264 = 1,
    GST_ZEDXONESRC_SVO_COMPRESSION_H265 = 2,
    GST_ZEDXONESRC_SVO_COMPRESSION_H264_LOSSLESS = 3,
    GST_ZEDXONESRC_SVO_COMPRESSION_H265_LOSSLESS = 4,
} GstZedXOneSrcSvoCompression;

#define GST_TYPE_ZEDXONE_SVO_COMPRESSION (gst_zedxonesrc_svo_compression_get_type())
static GType gst_zedxonesrc_svo_compression_get_type(void) {
    static GType zedxonesrc_svo_compression_type = 0;

    if (!zedxonesrc_svo_compression_type) {
        static GEnumValue pattern_types[] = {
            {GST_ZEDXONESRC_SVO_COMPRESSION_LOSSLESS, "Lossless (PNG/ZSTD, CPU)", "LOSSLESS"},
            {GST_ZEDXONESRC_SVO_COMPRESSION_H264, "H264 (GPU)", "H264"},
            {GST_ZEDXONESRC_SVO_COMPRESSION_H265, "H265/HEVC (GPU)", "H265"},
            {GST_ZEDXONESRC_SVO_COMPRESSION_H264_LOSSLESS, "H264 Lossless (GPU)", "H264_LOSSLESS"},
            {GST_ZEDXONESRC_SVO_COMPRESSION_H265_LOSSLESS, "H265 Lossless (GPU)", "H265_LOSSLESS"},
            {0, NULL, NULL},
        };

        zedxonesrc_svo_compression_type =
            g_enum_register_static("GstZedXOneSrcSvoCompression", pattern_types);
    }

    return zedxonesrc_svo_compression_type;
}

#define GST_TYPE_ZEDXONE_STREAM_TYPE (gst_zedxonesrc_stream_type_get_type())
static GType gst_zedxonesrc_stream_type_get_type(void) {
    static GType zedxonesrc_stream_type_type = 0;

    if (!zedxonesrc_stream_type_type) {
        static GEnumValue pattern_types[] = {
            {GST_ZEDXONESRC_STREAM_AUTO,
             "Auto-negotiate format based on downstream (prefer NV12 zero-copy)",
             "Auto [prefer NV12 zero-copy]"},
            {GST_ZEDXONESRC_STREAM_IMAGE, "8 bits- 4 channels image", "Image [BGRA]"},
#ifdef SL_ENABLE_ADVANCED_CAPTURE_API
            {GST_ZEDXONESRC_RAW_NV12, "Zero-copy NV12 raw buffer", "Raw NV12 zero-copy [NV12]"},
#endif
            {0, NULL, NULL},
        };

        zedxonesrc_stream_type_type =
            g_enum_register_static("GstZedXOneSrcStreamType", pattern_types);
    }

    return zedxonesrc_stream_type_type;
}

#define GST_TYPE_ZEDXONE_RESOL (gst_zedxonesrc_resol_get_type())
static GType gst_zedxonesrc_resol_get_type(void) {
    static GType zedxonesrc_resol_type = 0;

    if (!zedxonesrc_resol_type) {
        static GEnumValue pattern_types[] = {
            {static_cast<gint>(GST_ZEDXONESRC_4K), "3840x2160 (only ZED X One 4K)", "4K"},
            {static_cast<gint>(GST_ZEDXONESRC_QHDPLUS), "3200x1800 (only ZED X One 4K)", "QHDPLUS"},
            {static_cast<gint>(GST_ZEDXONESRC_1200P), "1920x1200", "HD1200"},
            {static_cast<gint>(GST_ZEDXONESRC_1080P), "1920x1080", "HD1080"},
            {static_cast<gint>(GST_ZEDXONESRC_SVGA), "960x600 (only ZED X One GS and Core)", "SVGA"},
            {static_cast<gint>(GST_ZEDXONESRC_HD1536), "1920x1536 (only ZED X One HDR)", "HD1536"},
#if GST_ZEDXONESRC_SDK_AT_LEAST(5, 3)
            {static_cast<gint>(GST_ZEDXONESRC_XVGA), "960x768 (only ZED X One HDR)", "XVGA"},
            {static_cast<gint>(GST_ZEDXONESRC_TXGA), "640x512 (only ZED X One HDR)", "TXGA"},
#endif
            {0, NULL, NULL},
        };

        zedxonesrc_resol_type = g_enum_register_static("GstZedXOneSrcResol", pattern_types);
    }

    return zedxonesrc_resol_type;
}

#define GST_TYPE_ZED_FPS (gst_zedxonesrc_fps_get_type())
static GType gst_zedxonesrc_fps_get_type(void) {
    static GType zedxonesrc_fps_type = 0;

    if (!zedxonesrc_fps_type) {
        static GEnumValue pattern_types[] = {
            {GST_ZEDXONESRC_120FPS, "Only with SVGA. Not with ZED X One 4K", "120 FPS"},
            {GST_ZEDXONESRC_60FPS, "Not available with 4K mode and with ZED X One HDR", "60  FPS"},
            {GST_ZEDXONESRC_30FPS, "Available with all the resolutions", "30  FPS"},
            {GST_ZEDXONESRC_15FPS, "Available with all the resolutions", "15  FPS"},
            {0, NULL, NULL},
        };

        zedxonesrc_fps_type = g_enum_register_static("GstZedXOneSrcFPS", pattern_types);
    }

    return zedxonesrc_fps_type;
}

#define GST_TYPE_ZEDXONE_UNIT (gst_zedxonesrc_unit_get_type())
static GType gst_zedxonesrc_unit_get_type(void) {
    static GType zedxonesrc_unit_type = 0;

    if (!zedxonesrc_unit_type) {
        static GEnumValue pattern_types[] = {
            {static_cast<gint>(GST_ZEDXONESRC_UNIT_MILLIMETER), "Millimeter", "MILLIMETER"},
            {static_cast<gint>(GST_ZEDXONESRC_UNIT_CENTIMETER), "Centimeter", "CENTIMETER"},
            {static_cast<gint>(GST_ZEDXONESRC_UNIT_METER), "Meter", "METER"},
            {static_cast<gint>(GST_ZEDXONESRC_UNIT_INCH), "Inch", "INCH"},
            {static_cast<gint>(GST_ZEDXONESRC_UNIT_FOOT), "Foot", "FOOT"},
            {0, NULL, NULL},
        };

        zedxonesrc_unit_type = g_enum_register_static("GstZedXOneSrcUnit", pattern_types);
    }

    return zedxonesrc_unit_type;
}

#define GST_TYPE_ZEDXONE_COORD_SYS (gst_zedxonesrc_coord_sys_get_type())
static GType gst_zedxonesrc_coord_sys_get_type(void) {
    static GType zedxonesrc_coord_sys_type = 0;

    if (!zedxonesrc_coord_sys_type) {
        static GEnumValue pattern_types[] = {
            {static_cast<gint>(GST_ZEDXONESRC_COORD_IMAGE),
             "Standard image (0,0) at top left corner", "IMAGE"},
            {static_cast<gint>(GST_ZEDXONESRC_COORD_LEFT_HANDED_Y_UP),
             "Left handed, Y up and Z forward", "LEFT_HANDED_Y_UP"},
            {static_cast<gint>(GST_ZEDXONESRC_COORD_RIGHT_HANDED_Y_UP),
             "Right handed, Y up and Z backward", "RIGHT_HANDED_Y_UP"},
            {static_cast<gint>(GST_ZEDXONESRC_COORD_RIGHT_HANDED_Z_UP),
             "Right handed, Z up and Y forward", "RIGHT_HANDED_Z_UP"},
            {static_cast<gint>(GST_ZEDXONESRC_COORD_LEFT_HANDED_Z_UP),
             "Left handed, Z up and Y forward", "LEFT_HANDED_Z_UP"},
            {static_cast<gint>(GST_ZEDXONESRC_COORD_RIGHT_HANDED_Z_UP_X_FWD),
             "Right handed, Z up and X forward", "RIGHT_HANDED_Z_UP_X_FWD"},
            {0, NULL, NULL},
        };

        zedxonesrc_coord_sys_type = g_enum_register_static("GstZedXOneSrcCoordSys", pattern_types);
    }

    return zedxonesrc_coord_sys_type;
}

/* pad templates */
#if GST_ZEDXONESRC_SDK_AT_LEAST(5, 6)
#define GST_TYPE_ZEDXONE_IMU_SAMPLING_RATE (gst_zedxonesrc_imu_sampling_rate_get_type())
static GType gst_zedxonesrc_imu_sampling_rate_get_type(void) {
    static GType zedxonesrc_imu_sampling_rate_type = 0;

    if (!zedxonesrc_imu_sampling_rate_type) {
        static GEnumValue pattern_types[] = {
            {GST_ZEDXONESRC_IMU_RATE_DEFAULT, "Camera default (200 Hz)", "DEFAULT"},
            {GST_ZEDXONESRC_IMU_RATE_200HZ, "200 Hz", "HZ_200"},
            {GST_ZEDXONESRC_IMU_RATE_400HZ, "400 Hz (ZED X driver 1.5.0 or newer)", "HZ_400"},
            {GST_ZEDXONESRC_IMU_RATE_OFF, "The camera is opened without its IMU", "OFF"},
            {0, NULL, NULL},
        };

        zedxonesrc_imu_sampling_rate_type =
            g_enum_register_static("GstZedXOneSrcImuSamplingRate", pattern_types);
    }

    return zedxonesrc_imu_sampling_rate_type;
}

#define GST_TYPE_ZEDXONE_ACCEL_RANGE (gst_zedxonesrc_accel_range_get_type())
static GType gst_zedxonesrc_accel_range_get_type(void) {
    static GType zedxonesrc_accel_range_type = 0;

    if (!zedxonesrc_accel_range_type) {
        static GEnumValue pattern_types[] = {
            {GST_ZEDXONESRC_ACCEL_RANGE_DEFAULT, "Camera default (+/-12 g)", "DEFAULT"},
            {GST_ZEDXONESRC_ACCEL_RANGE_3G, "+/-3 g", "G_3"},
            {GST_ZEDXONESRC_ACCEL_RANGE_6G, "+/-6 g", "G_6"},
            {GST_ZEDXONESRC_ACCEL_RANGE_12G, "+/-12 g", "G_12"},
            {GST_ZEDXONESRC_ACCEL_RANGE_24G, "+/-24 g", "G_24"},
            {0, NULL, NULL},
        };

        zedxonesrc_accel_range_type =
            g_enum_register_static("GstZedXOneSrcAccelRange", pattern_types);
    }

    return zedxonesrc_accel_range_type;
}

#define GST_TYPE_ZEDXONE_GYRO_RANGE (gst_zedxonesrc_gyro_range_get_type())
static GType gst_zedxonesrc_gyro_range_get_type(void) {
    static GType zedxonesrc_gyro_range_type = 0;

    if (!zedxonesrc_gyro_range_type) {
        static GEnumValue pattern_types[] = {
            {GST_ZEDXONESRC_GYRO_RANGE_DEFAULT, "Camera default (+/-1000 deg/s)", "DEFAULT"},
            {GST_ZEDXONESRC_GYRO_RANGE_250DPS, "+/-250 deg/s", "DPS_250"},
            {GST_ZEDXONESRC_GYRO_RANGE_500DPS, "+/-500 deg/s", "DPS_500"},
            {GST_ZEDXONESRC_GYRO_RANGE_1000DPS, "+/-1000 deg/s", "DPS_1000"},
            {GST_ZEDXONESRC_GYRO_RANGE_2000DPS, "+/-2000 deg/s", "DPS_2000"},
            {0, NULL, NULL},
        };

        zedxonesrc_gyro_range_type =
            g_enum_register_static("GstZedXOneSrcGyroRange", pattern_types);
    }

    return zedxonesrc_gyro_range_type;
}
#endif

static GstStaticPadTemplate gst_zedxonesrc_src_template = GST_STATIC_PAD_TEMPLATE(
    "src", GST_PAD_SRC, GST_PAD_ALWAYS,
    GST_STATIC_CAPS(("video/x-raw, "   // Color 4K
                     "format = (string)BGRA, "
                     "width = (int)3840, "
                     "height = (int)2160, "
                     "framerate = (fraction) { 15, 30 }"
                     ";"
                     "video/x-raw, "   // Color QHDPLUS
                     "format = (string)BGRA, "
                     "width = (int)3200, "
                     "height = (int)1800, "
                     "framerate = (fraction) { 15, 30 }"
                     ";"
                     "video/x-raw, "   // Color HD1200
                     "format = (string)BGRA, "
                     "width = (int)1920, "
                     "height = (int)1200, "
                     "framerate = (fraction) { 15, 30, 60 }"
                     ";"
                     "video/x-raw, "   // Color HD1080
                     "format = (string)BGRA, "
                     "width = (int)1920, "
                     "height = (int)1080, "
                     "framerate = (fraction) { 15, 30, 60 }"
                     ";"
                     "video/x-raw, "   // Color SVGA
                     "format = (string)BGRA, "
                     "width = (int)960, "
                     "height = (int)600, "
                     "framerate = (fraction) { 15, 30, 60, 120 }"
                     ";"
                     "video/x-raw, "   // Color HD1536 (ZED X One HDR)
                     "format = (string)BGRA, "
                     "width = (int)1920, "
                     "height = (int)1536, "
                     "framerate = (fraction) { 15, 30 }"
                     ";"
                     "video/x-raw, "   // Color XVGA (ZED X One HDR)
                     "format = (string)BGRA, "
                     "width = (int)960, "
                     "height = (int)768, "
                     "framerate = (fraction) { 15, 30 }"
                     ";"
                     "video/x-raw, "   // Color TXGA (ZED X One HDR)
                     "format = (string)BGRA, "
                     "width = (int)640, "
                     "height = (int)512, "
                     "framerate = (fraction) { 15, 30 }"
#ifdef SL_ENABLE_ADVANCED_CAPTURE_API
                     ";"
                     "video/x-raw(memory:NVMM), "   // NV12 4K (zero-copy)
                     "format = (string)NV12, "
                     "width = (int)3840, "
                     "height = (int)2160, "
                     "framerate = (fraction) { 15, 30 }"
                     ";"
                     "video/x-raw(memory:NVMM), "   // NV12 QHDPLUS (zero-copy)
                     "format = (string)NV12, "
                     "width = (int)3200, "
                     "height = (int)1800, "
                     "framerate = (fraction) { 15, 30 }"
                     ";"
                     "video/x-raw(memory:NVMM), "   // NV12 HD1200 (zero-copy)
                     "format = (string)NV12, "
                     "width = (int)1920, "
                     "height = (int)1200, "
                     "framerate = (fraction) { 15, 30, 60 }"
                     ";"
                     "video/x-raw(memory:NVMM), "   // NV12 HD1080 (zero-copy)
                     "format = (string)NV12, "
                     "width = (int)1920, "
                     "height = (int)1080, "
                     "framerate = (fraction) { 15, 30, 60 }"
                     ";"
                     "video/x-raw(memory:NVMM), "   // NV12 SVGA (zero-copy)
                     "format = (string)NV12, "
                     "width = (int)960, "
                     "height = (int)600, "
                     "framerate = (fraction) { 15, 30, 60, 120 }"
#endif
                     )));

/* Tools */
bool resol_to_w_h(const GstZedXOneSrcRes &resol, guint32 &out_w, guint32 &out_h) {
    switch (resol) {
    case GST_ZEDXONESRC_SVGA:
        out_w = 960;
        out_h = 600;
        break;

    case GST_ZEDXONESRC_1080P:
        out_w = 1920;
        out_h = 1080;
        break;

    case GST_ZEDXONESRC_1200P:
        out_w = 1920;
        out_h = 1200;
        break;

    case GST_ZEDXONESRC_QHDPLUS:
        out_w = 3200;
        out_h = 1800;
        break;

    case GST_ZEDXONESRC_4K:
        out_w = 3840;
        out_h = 2160;
        break;

    case GST_ZEDXONESRC_HD1536:
        out_w = 1920;
        out_h = 1536;
        break;

    case GST_ZEDXONESRC_XVGA:
        out_w = 960;
        out_h = 768;
        break;

    case GST_ZEDXONESRC_TXGA:
        out_w = 640;
        out_h = 512;
        break;

    default:
        out_w = -1;
        out_h = -1;
        return false;
    }

    return true;
}

/* class initialization */
G_DEFINE_TYPE(GstZedXOneSrc, gst_zedxonesrc, GST_TYPE_PUSH_SRC);

static void gst_zedxonesrc_class_init(GstZedXOneSrcClass *klass) {
    GObjectClass *gobject_class = G_OBJECT_CLASS(klass);
    GstElementClass *gstelement_class = GST_ELEMENT_CLASS(klass);
    GstBaseSrcClass *gstbasesrc_class = GST_BASE_SRC_CLASS(klass);
    GstPushSrcClass *gstpushsrc_class = GST_PUSH_SRC_CLASS(klass);

    gobject_class->set_property = gst_zedxonesrc_set_property;
    gobject_class->get_property = gst_zedxonesrc_get_property;
    gobject_class->dispose = gst_zedxonesrc_dispose;
    gobject_class->finalize = gst_zedxonesrc_finalize;

    gst_element_class_add_pad_template(gstelement_class,
                                       gst_static_pad_template_get(&gst_zedxonesrc_src_template));

    gst_element_class_set_static_metadata(
        gstelement_class, "ZED X One Camera Source GS/4K", "Source/Video",
        "Stereolabs ZED X One GS/4K Camera source", "Stereolabs <support@stereolabs.com>");

    gstbasesrc_class->start = GST_DEBUG_FUNCPTR(gst_zedxonesrc_start);
    gstbasesrc_class->stop = GST_DEBUG_FUNCPTR(gst_zedxonesrc_stop);
    gstbasesrc_class->get_caps = GST_DEBUG_FUNCPTR(gst_zedxonesrc_get_caps);
    gstbasesrc_class->set_caps = GST_DEBUG_FUNCPTR(gst_zedxonesrc_set_caps);
    gstbasesrc_class->negotiate = GST_DEBUG_FUNCPTR(gst_zedxonesrc_negotiate);
    gstbasesrc_class->unlock = GST_DEBUG_FUNCPTR(gst_zedxonesrc_unlock);
    gstbasesrc_class->unlock_stop = GST_DEBUG_FUNCPTR(gst_zedxonesrc_unlock_stop);
    gstbasesrc_class->query = GST_DEBUG_FUNCPTR(gst_zedxonesrc_query);

    gstpushsrc_class->fill = GST_DEBUG_FUNCPTR(gst_zedxonesrc_fill);
#ifdef SL_ENABLE_ADVANCED_CAPTURE_API
    gstpushsrc_class->create = GST_DEBUG_FUNCPTR(gst_zedxonesrc_create);
#endif

    /* Install GObject properties */
    g_object_class_install_property(
        gobject_class, PROP_CAM_RES,
        g_param_spec_enum("camera-resolution", "Camera Resolution", "Camera Resolution",
                          GST_TYPE_ZEDXONE_RESOL, DEFAULT_PROP_CAM_RES,
                          (GParamFlags) (G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS)));

    g_object_class_install_property(
        gobject_class, PROP_CAM_FPS,
        g_param_spec_enum("camera-fps", "Camera frame rate", "Camera frame rate", GST_TYPE_ZED_FPS,
                          DEFAULT_PROP_CAM_FPS,
                          (GParamFlags) (G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS)));

    g_object_class_install_property(
        gobject_class, PROP_STREAM_TYPE,
        g_param_spec_enum("stream-type", "Image stream type", "Image stream type",
                          GST_TYPE_ZEDXONE_STREAM_TYPE, DEFAULT_PROP_STREAM_TYPE,
                          (GParamFlags) (G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS)));

    g_object_class_install_property(
        gobject_class, PROP_VERBOSE_LVL,
        g_param_spec_int("verbose-level", "ZED SDK Verbose level", "ZED SDK Verbose level", 0, 999,
                         DEFAULT_PROP_VERBOSE_LVL,
                         (GParamFlags) (G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS)));

    g_object_class_install_property(
        gobject_class, PROP_TIMEOUT_SEC,
        g_param_spec_float("camera-timeout", "Open Timeout [sec]",
                           "Connection opening timeout in seconds", 0.5f, 86400.f,
                           DEFAULT_PROP_TIMEOUT_SEC,
                           (GParamFlags) (G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS)));

    g_object_class_install_property(
        gobject_class, PROP_CAM_ID,
        g_param_spec_int("camera-id", "Camera ID", "Select camera from cameraID", -1, 255,
                         DEFAULT_PROP_CAM_ID,
                         (GParamFlags) (G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS)));

    g_object_class_install_property(
        gobject_class, PROP_CAM_SN,
        g_param_spec_int64("camera-sn", "Camera Serial Number",
                           "Select camera from the serial number", 0, 999999999,
                           DEFAULT_PROP_CAM_SN,
                           (GParamFlags) (G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS)));

    g_object_class_install_property(
        gobject_class, PROP_SVO_FILE,
        g_param_spec_string("svo-file-path", "SVO file", "Input from SVO file",
                            DEFAULT_PROP_SVO_FILE,
                            (GParamFlags) (G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS)));

    g_object_class_install_property(
        gobject_class, PROP_STREAM_IP,
        g_param_spec_string("input-stream-ip", "Input Stream IP",
                            "Specify IP address when using streaming input", DEFAULT_PROP_STREAM_IP,
                            (GParamFlags) (G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS)));

    g_object_class_install_property(
        gobject_class, PROP_STREAM_PORT,
        g_param_spec_int("input-stream-port", "Input Stream Port",
                         "Specify port when using streaming input", 1, G_MAXUINT16,
                         DEFAULT_PROP_STREAM_PORT,
                         (GParamFlags) (G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS)));

    g_object_class_install_property(
        gobject_class, PROP_OPENCV_CALIB_FILE,
        g_param_spec_string("opencv-calibration-file", "Optional OpenCV Calibration File",
                            "Optional OpenCV Calibration File", DEFAULT_PROP_OPENCV_CALIB_FILE,
                            (GParamFlags) (G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS)));

    g_object_class_install_property(
        gobject_class, PROP_IMAGE_FLIP,
        g_param_spec_boolean("camera-flip", "Camera flip status",
                             "Mirror image vertically if camera is flipped", DEFAULT_PROP_CAM_FLIP,
                             (GParamFlags) (G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS)));

    g_object_class_install_property(
        gobject_class, PROP_ENABLE_HDR,
        g_param_spec_boolean(
            "enable-hdr", "HDR status", "Enable HDR if supported by resolution and frame rate.",
            DEFAULT_PROP_ENABLE_HDR, (GParamFlags) (G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS)));

    // SVO Recording properties
    g_object_class_install_property(
        gobject_class, PROP_SVO_REC_ENABLE,
        g_param_spec_boolean(
            "svo-recording-enable", "SVO Recording: Enable",
            "Start/stop SVO recording at runtime (requires svo-recording-filename to be set)",
            DEFAULT_PROP_SVO_REC_ENABLE,
            (GParamFlags) (G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS)));

    g_object_class_install_property(
        gobject_class, PROP_SVO_REC_FILENAME,
        g_param_spec_string("svo-recording-filename", "SVO Recording: Filename",
                            "Output filename for SVO recording (.svo2 extension recommended)",
                            DEFAULT_PROP_SVO_REC_FILENAME,
                            (GParamFlags) (G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS)));

    g_object_class_install_property(
        gobject_class, PROP_SVO_REC_COMPRESSION,
        g_param_spec_enum("svo-recording-compression", "SVO Recording: Compression Mode",
                          "Compression mode for SVO recording", GST_TYPE_ZEDXONE_SVO_COMPRESSION,
                          DEFAULT_PROP_SVO_REC_COMPRESSION,
                          (GParamFlags) (G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS)));

    g_object_class_install_property(
        gobject_class, PROP_SVO_REAL_TIME,
        g_param_spec_boolean("svo-real-time-mode", "SVO Real Time Mode", "SVO Real Time Mode",
                             DEFAULT_PROP_SVO_REAL_TIME,
                             (GParamFlags) (G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS)));

    g_object_class_install_property(
        gobject_class, PROP_COORD_UNIT,
        g_param_spec_enum("coordinate-units", "SDK Coordinate Units", "SDK Coordinate Units",
                          GST_TYPE_ZEDXONE_UNIT, DEFAULT_PROP_COORD_UNIT,
                          (GParamFlags) (G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS)));

    g_object_class_install_property(
        gobject_class, PROP_COORD_SYS,
        g_param_spec_enum("coordinate-system", "SDK Coordinate System", "SDK Coordinate System",
                          GST_TYPE_ZEDXONE_COORD_SYS, DEFAULT_PROP_COORD_SYS,
                          (GParamFlags) (G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS)));

    g_object_class_install_property(
        gobject_class, PROP_SDK_LOG_FILE,
        g_param_spec_string("sdk-verbose-log-file", "SDK Verbose Log File", "SDK Verbose Log File",
                            DEFAULT_PROP_SDK_LOG_FILE,
                            (GParamFlags) (G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS)));

    g_object_class_install_property(
        gobject_class, PROP_SETTINGS_PATH,
        g_param_spec_string("optional-settings-path", "Optional Settings Path",
                            "Optional Settings Path", DEFAULT_PROP_SETTINGS_PATH,
                            (GParamFlags) (G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS)));

    g_object_class_install_property(
        gobject_class, PROP_ASYNC_RECOVERY,
        g_param_spec_boolean("async-grab-camera-recovery", "Async Grab Camera Recovery",
                             "Do not block while the camera does not deliver images: the pipeline "
                             "can still be stopped or paused meanwhile, and the stream resumes "
                             "when the camera is back",
                             DEFAULT_PROP_ASYNC_RECOVERY,
                             (GParamFlags) (G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS)));

    g_object_class_install_property(
        gobject_class, PROP_CAMERA_RECOVERY_TIMEOUT_SEC,
        g_param_spec_float("camera-recovery-timeout-sec", "Camera Recovery Timeout Seconds",
                           "How long to wait for a restarting camera (ZED X One reboot, recovery "
                           "of the capture) before stopping the stream with an error, in seconds. "
                           "0 stops the stream at once",
                           0.0f, 600.0f, DEFAULT_PROP_CAMERA_RECOVERY_TIMEOUT_SEC,
                           (GParamFlags) (G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS)));

    g_object_class_install_property(
        gobject_class, PROP_SATURATION,
        g_param_spec_int("ctrl-saturation", "Camera control: saturation", "Image saturation", 0, 8,
                         DEFAULT_PROP_SATURATION,
                         (GParamFlags) (G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS)));

    g_object_class_install_property(
        gobject_class, PROP_SHARPNESS,
        g_param_spec_int("ctrl-sharpness", "Camera control: sharpness", "Image sharpness", 0, 8,
                         DEFAULT_PROP_SHARPNESS,
                         (GParamFlags) (G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS)));

    g_object_class_install_property(
        gobject_class, PROP_GAMMA,
        g_param_spec_int("ctrl-gamma", "Camera control: gamma", "Image gamma", 1, 9,
                         DEFAULT_PROP_GAMMA,
                         (GParamFlags) (G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS)));

    g_object_class_install_property(
        gobject_class, PROP_AUTO_WB,
        g_param_spec_boolean("ctrl-whitebalance-auto", "Camera control: automatic whitebalance",
                             "Image automatic white balance", DEFAULT_PROP_AUTO_WB,
                             (GParamFlags) (G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS)));

    g_object_class_install_property(
        gobject_class, PROP_WB_TEMP,
        g_param_spec_int("ctrl-whitebalance-temperature",
                         "Camera control: white balance temperature",
                         "Image white balance temperature", 2800, 6500, DEFAULT_PROP_WB_TEMP,
                         (GParamFlags) (G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS)));

    g_object_class_install_property(
        gobject_class, PROP_AUTO_EXPOSURE,
        g_param_spec_boolean("ctrl-auto-exposure", "Camera control: Automatic Exposure",
                             "Enable Automatic Exposure", DEFAULT_PROP_AUTO_EXPOSURE,
                             (GParamFlags) (G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS)));

    g_object_class_install_property(
        gobject_class, PROP_EXPOSURE,
        g_param_spec_int("ctrl-exposure-time", "Camera control: Exposure time [µsec]",
                         "Exposure time in microseconds", PROP_EXPOSURE_HW_MIN,
                         DEFAULT_PROP_EXPOSURE_RANGE_MAX, DEFAULT_PROP_EXPOSURE,
                         (GParamFlags) (G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS)));

    g_object_class_install_property(
        gobject_class, PROP_EXPOSURE_RANGE_MIN,
        g_param_spec_int("ctrl-auto-exposure-range-min",
                         "Camera control: Minimum Exposure time [µsec]",
                         "Minimum exposure time in microseconds for the automatic exposure setting",
                         PROP_EXPOSURE_HW_MIN, DEFAULT_PROP_EXPOSURE_RANGE_MAX,
                         DEFAULT_PROP_EXPOSURE_RANGE_MIN,
                         (GParamFlags) (G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS)));

    g_object_class_install_property(
        gobject_class, PROP_EXPOSURE_RANGE_MAX,
        g_param_spec_int("ctrl-auto-exposure-range-max",
                         "Camera control: Maximum Exposure time [µsec]",
                         "Maximum exposure time in microseconds for the automatic exposure setting",
                         PROP_EXPOSURE_HW_MIN, DEFAULT_PROP_EXPOSURE_RANGE_MAX,
                         DEFAULT_PROP_EXPOSURE_RANGE_MAX,
                         (GParamFlags) (G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS)));

    g_object_class_install_property(
        gobject_class, PROP_EXP_COMPENSATION,
        g_param_spec_int("ctrl-exposure-compensation", "Camera control: Exposure Compensation",
                         "Exposure Compensation", 0, 100, DEFAULT_PROP_EXP_COMPENSATION,
                         (GParamFlags) (G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS)));

    g_object_class_install_property(
        gobject_class, PROP_AUTO_ANALOG_GAIN,
        g_param_spec_boolean("ctrl-auto-analog-gain", "Camera control: Automatic Analog Gain",
                             "Enable Automatic Analog Gain", DEFAULT_PROP_AUTO_ANALOG_GAIN,
                             (GParamFlags) (G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS)));

    g_object_class_install_property(
        gobject_class, PROP_ANALOG_GAIN,
        g_param_spec_int("ctrl-analog-gain", "Analog Gain", "Camera control: Analog Gain value",
                         DEFAULT_PROP_ANALOG_GAIN_RANGE_MIN, DEFAULT_PROP_ANALOG_GAIN_RANGE_MAX,
                         DEFAULT_PROP_ANALOG_GAIN,
                         (GParamFlags) (G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS)));

    g_object_class_install_property(
        gobject_class, PROP_ANALOG_GAIN_RANGE_MIN,
        g_param_spec_int("ctrl-auto-analog-gain-range-min",
                         "Camera control: Minimum Automatic Analog Gain",
                         "Minimum Analog Gain for the automatic analog gain setting",
                         DEFAULT_PROP_ANALOG_GAIN_RANGE_MIN, DEFAULT_PROP_ANALOG_GAIN_RANGE_MAX,
                         DEFAULT_PROP_ANALOG_GAIN_RANGE_MIN,
                         (GParamFlags) (G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS)));

    g_object_class_install_property(
        gobject_class, PROP_ANALOG_GAIN_RANGE_MAX,
        g_param_spec_int("ctrl-auto-analog-gain-range-max",
                         "Camera control: Maximum Automatic Analog Gain",
                         "Maximum Analog Gain for the automatic analog gain setting",
                         DEFAULT_PROP_ANALOG_GAIN_RANGE_MIN, DEFAULT_PROP_ANALOG_GAIN_RANGE_MAX,
                         DEFAULT_PROP_ANALOG_GAIN_RANGE_MAX,
                         (GParamFlags) (G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS)));

    g_object_class_install_property(
        gobject_class, PROP_AUTO_DIGITAL_GAIN,
        g_param_spec_boolean("ctrl-auto-digital-gain", "Camera control: Automatic Digital Gain",
                             "Enable Automatic Digital Gain", DEFAULT_PROP_AUTO_DIGITAL_GAIN,
                             (GParamFlags) (G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS)));

    g_object_class_install_property(
        gobject_class, PROP_DIGITAL_GAIN,
        g_param_spec_int("ctrl-digital-gain", "Camera control: Digital Gain", "Digital Gain value",
                         DEFAULT_PROP_DIGITAL_GAIN_RANGE_MIN, DEFAULT_PROP_DIGITAL_GAIN_RANGE_MAX,
                         DEFAULT_PROP_DIGITAL_GAIN,
                         (GParamFlags) (G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS)));

    g_object_class_install_property(
        gobject_class, PROP_DIGITAL_GAIN_RANGE_MIN,
        g_param_spec_int("ctrl-auto-digital-gain-range-min",
                         "Camera control: Minimum Automatic Digital Gain",
                         "Minimum Digital Gain for the automatic digital gain setting",
                         DEFAULT_PROP_DIGITAL_GAIN_RANGE_MIN, DEFAULT_PROP_DIGITAL_GAIN_RANGE_MAX,
                         DEFAULT_PROP_DIGITAL_GAIN_RANGE_MIN,
                         (GParamFlags) (G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS)));

    g_object_class_install_property(
        gobject_class, PROP_DIGITAL_GAIN_RANGE_MAX,
        g_param_spec_int("ctrl-auto-digital-gain-range-max",
                         "Camera control: Maximum Automatic Digital Gain",
                         "Maximum Digital Gain for the automatic digital gain setting",
                         DEFAULT_PROP_DIGITAL_GAIN_RANGE_MIN, DEFAULT_PROP_DIGITAL_GAIN_RANGE_MAX,
                         DEFAULT_PROP_DIGITAL_GAIN_RANGE_MAX,
                         (GParamFlags) (G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS)));

    g_object_class_install_property(
        gobject_class, PROP_DENOISING,
        g_param_spec_int("ctrl-denoising", "Camera control: Denoising", "Denoising factor", 0, 100,
                         DEFAULT_PROP_DENOISING,
                         (GParamFlags) (G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS)));

    g_object_class_install_property(
        gobject_class, PROP_OUTPUT_RECTIFIED_IMAGE,
        g_param_spec_boolean(
            "output-rectified-image", "Output rectified image",
            "Enable image rectification (disable for custom optics without calibration)",
            DEFAULT_PROP_OUTPUT_RECTIFIED_IMAGE,
            (GParamFlags) (G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS)));

#if GST_ZEDXONESRC_SDK_AT_LEAST(5, 6)
    g_object_class_install_property(
        gobject_class, PROP_COLOR_CORRECTION_MATRIX,
        g_param_spec_string("ctrl-color-correction-matrix",
                            "Camera control: color correction matrix",
                            "3x3 matrix converting the sensor RGB values to linear sRGB, row by "
                            "row: 9 numbers separated by spaces or commas. Empty for the color "
                            "correction of the camera. Can be changed while playing",
                            DEFAULT_PROP_COLOR_CORRECTION_MATRIX,
                            (GParamFlags) (G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS)));

    g_object_class_install_property(
        gobject_class, PROP_IMU_SAMPLING_RATE,
        g_param_spec_enum("imu-sampling-rate", "IMU Sampling Rate",
                          "IMU sampling rate. OFF opens the camera without its IMU",
                          GST_TYPE_ZEDXONE_IMU_SAMPLING_RATE, DEFAULT_PROP_IMU_SAMPLING_RATE,
                          (GParamFlags) (G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS)));

    g_object_class_install_property(
        gobject_class, PROP_IMU_ACCEL_RANGE,
        g_param_spec_enum("imu-accelerometer-range", "IMU Accelerometer Range",
                          "Full-scale range of the accelerometer, with ZED X driver 1.5.0 or "
                          "newer: a smaller range gives a finer resolution, a larger one avoids "
                          "saturation",
                          GST_TYPE_ZEDXONE_ACCEL_RANGE, DEFAULT_PROP_IMU_ACCEL_RANGE,
                          (GParamFlags) (G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS)));

    g_object_class_install_property(
        gobject_class, PROP_IMU_GYRO_RANGE,
        g_param_spec_enum("imu-gyroscope-range", "IMU Gyroscope Range",
                          "Full-scale range of the gyroscope, with ZED X driver 1.5.0 or newer",
                          GST_TYPE_ZEDXONE_GYRO_RANGE, DEFAULT_PROP_IMU_GYRO_RANGE,
                          (GParamFlags) (G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS)));
#endif
}

static void gst_zedxonesrc_reset(GstZedXOneSrc *src) {
#ifdef SL_ENABLE_ADVANCED_CAPTURE_API
    g_mutex_lock(&src->_closeLock);
    gint in_use = g_atomic_int_get(&src->_rawBuffersInUse);
    if (in_use > 0 && src->_zed->isOpened()) {
        // Closing now would free the images still used downstream
        GST_INFO_OBJECT(src,
                        "%d images are still used downstream, the camera is closed once they "
                        "are released",
                        in_use);
        src->_closePending = TRUE;
    } else if (src->_zed->isOpened()) {
        src->_zed->close();
    }
    g_mutex_unlock(&src->_closeLock);
#else
    if (src->_zed->isOpened()) {
        src->_zed->close();
    }
#endif

    src->_outFramesize = 0;
    src->_isStarted = FALSE;
    src->_wait.camera_restarting = FALSE;
    src->_wait.fallback_reported = FALSE;
    src->_bufferIndex = 0;

    if (src->_caps) {
        gst_caps_unref(src->_caps);
        src->_caps = NULL;
    }
}

/* Try to enable SVO recording on an open camera.
 * Returns TRUE if recording was successfully started, FALSE otherwise.
 * Note: _svoRecEnable is never modified here — only set_property controls it. */
static gboolean gst_zedxonesrc_start_svo_recording(GstZedXOneSrc *src) {
    if (src->_svoRecActive) {
        return TRUE;   // Already recording
    }

    if (!src->_svoRecFilename || src->_svoRecFilename->len == 0) {
        GST_WARNING_OBJECT(src, "Cannot start SVO recording: filename not set");
        return FALSE;
    }

    sl::RecordingParameters rec_params;
    rec_params.video_filename.set(src->_svoRecFilename->str);
    rec_params.compression_mode = static_cast<sl::SVO_COMPRESSION_MODE>(src->_svoRecCompression);

    sl::ERROR_CODE err = src->_zed->enableRecording(rec_params);
    if (err == sl::ERROR_CODE::SUCCESS) {
        src->_svoRecActive = TRUE;
        GST_INFO_OBJECT(src, "SVO recording started: %s", src->_svoRecFilename->str);
        return TRUE;
    }

    GST_WARNING_OBJECT(src, "Failed to start SVO recording: %s", sl::toString(err).c_str());
    return FALSE;
}

/* Stop SVO recording if currently active.
 * Only resets _svoRecActive — _svoRecEnable is never modified here
 * (only set_property controls the user's intent). */
static void gst_zedxonesrc_stop_svo_recording(GstZedXOneSrc *src) {
    if (!src->_svoRecActive) {
        return;   // Not recording, nothing to do
    }

    src->_zed->disableRecording();
    src->_svoRecActive = FALSE;
    GST_INFO_OBJECT(src, "SVO recording stopped");
}

static void gst_zedxonesrc_init(GstZedXOneSrc *src) {
    /* set source as live (no preroll) */
    gst_base_src_set_live(GST_BASE_SRC(src), TRUE);

    /* override default of BYTES to operate in time mode */
    gst_base_src_set_format(GST_BASE_SRC(src), GST_FORMAT_TIME);

    // ----> Parameters initialization
    src->_cameraResolution = DEFAULT_PROP_CAM_RES;
    src->_cameraFps = DEFAULT_PROP_CAM_FPS;
    src->_sdkVerboseLevel = DEFAULT_PROP_VERBOSE_LVL;
    src->_camTimeout_sec = DEFAULT_PROP_TIMEOUT_SEC;
    src->_cameraId = DEFAULT_PROP_CAM_ID;
    src->_cameraSN = DEFAULT_PROP_CAM_SN;
    src->_svoFile = g_string_new(DEFAULT_PROP_SVO_FILE);
    src->_streamIp = g_string_new(DEFAULT_PROP_STREAM_IP);
    src->_streamPort = DEFAULT_PROP_STREAM_PORT;
    src->_opencvCalibrationFile = g_string_new(DEFAULT_PROP_OPENCV_CALIB_FILE);
    src->_cameraImageFlip = DEFAULT_PROP_CAM_FLIP;
    src->_enableHDR = DEFAULT_PROP_ENABLE_HDR;
    // SVO Recording
    src->_svoRecEnable = DEFAULT_PROP_SVO_REC_ENABLE;
    src->_svoRecFilename = g_string_new(DEFAULT_PROP_SVO_REC_FILENAME);
    src->_svoRecCompression = DEFAULT_PROP_SVO_REC_COMPRESSION;
    src->_svoRecActive = FALSE;
    src->_svoRealTime = DEFAULT_PROP_SVO_REAL_TIME;
    src->_coordUnit = DEFAULT_PROP_COORD_UNIT;
    src->_coordSys = DEFAULT_PROP_COORD_SYS;
    src->_sdkLogFile = g_string_new(DEFAULT_PROP_SDK_LOG_FILE);
    src->_settingsPath = g_string_new(DEFAULT_PROP_SETTINGS_PATH);
    src->_asyncRecovery = DEFAULT_PROP_ASYNC_RECOVERY;
    src->_cameraRecoveryTimeout_sec = DEFAULT_PROP_CAMERA_RECOVERY_TIMEOUT_SEC;

    src->_saturation = DEFAULT_PROP_SATURATION;
    src->_sharpness = DEFAULT_PROP_SHARPNESS;
    src->_gamma = DEFAULT_PROP_GAMMA;
    src->_autoWb = DEFAULT_PROP_AUTO_WB;
    src->_manualWb = DEFAULT_PROP_WB_TEMP;

    src->_autoExposure = DEFAULT_PROP_AUTO_EXPOSURE;
    src->_exposureRange_min = DEFAULT_PROP_EXPOSURE_RANGE_MIN;
    src->_exposureRange_max = DEFAULT_PROP_EXPOSURE_RANGE_MAX;
    src->_exposure_usec = DEFAULT_PROP_EXPOSURE;
    src->_exposureCompensation = DEFAULT_PROP_EXP_COMPENSATION;

    src->_autoAnalogGain = DEFAULT_PROP_AUTO_ANALOG_GAIN;
    src->_analogGainRange_min = DEFAULT_PROP_ANALOG_GAIN_RANGE_MIN;
    src->_analogGainRange_max = DEFAULT_PROP_ANALOG_GAIN_RANGE_MAX;
    src->_analogGain = DEFAULT_PROP_ANALOG_GAIN;

    src->_autoDigitalGain = DEFAULT_PROP_AUTO_DIGITAL_GAIN;
    src->_digitalGainRange_min = DEFAULT_PROP_DIGITAL_GAIN_RANGE_MIN;
    src->_digitalGainRange_max = DEFAULT_PROP_DIGITAL_GAIN_RANGE_MAX;
    src->_digitalGain = DEFAULT_PROP_DIGITAL_GAIN;

    src->_denoising = DEFAULT_PROP_DENOISING;
    src->_colorCorrectionMatrix = g_string_new(DEFAULT_PROP_COLOR_CORRECTION_MATRIX);
    src->_imuSamplingRate = DEFAULT_PROP_IMU_SAMPLING_RATE;
    src->_imuAccelRange = DEFAULT_PROP_IMU_ACCEL_RANGE;
    src->_imuGyroRange = DEFAULT_PROP_IMU_GYRO_RANGE;
    src->_outputRectifiedImage = DEFAULT_PROP_OUTPUT_RECTIFIED_IMAGE;
    src->_streamType = DEFAULT_PROP_STREAM_TYPE;
    src->_resolvedStreamType = -1;   // Not resolved yet
    // <---- Parameters initialization

    gst_zed_wait_init(&src->_wait);
    src->_caps = NULL;

    if (!src->_zed) {
        src->_zed = std::make_unique<sl::CameraOne>();
    }

#ifdef SL_ENABLE_ADVANCED_CAPTURE_API
    src->_rawBuffersInUse = 0;
    src->_closePending = FALSE;
    g_mutex_init(&src->_closeLock);
#endif

    gst_zedxonesrc_reset(src);
}

#if GST_ZEDXONESRC_SDK_AT_LEAST(5, 6)
// Applies the ctrl-color-correction-matrix property to the open camera. An invalid text fails the
// start, and is ignored with a warning while playing. A camera or an input that does not support it
// only gets a warning when a matrix is set.
static gboolean gst_zedxonesrc_apply_color_correction_matrix(GstZedXOneSrc *src,
                                                             gboolean at_start) {
    const gchar *text = src->_colorCorrectionMatrix->str;
    gboolean use_camera_ccm = TRUE;
    float coefficients[GST_ZED_CCM_SIZE];
    if (!gst_zed_parse_color_correction_matrix(text, &use_camera_ccm, coefficients)) {
        if (at_start) {
            GST_ELEMENT_ERROR(src, RESOURCE, SETTINGS,
                              ("Invalid ctrl-color-correction-matrix '%s': 9 numbers, row by row, "
                               "or an empty text are expected",
                               text),
                              (NULL));
            return FALSE;
        }
        GST_ELEMENT_WARNING(src, RESOURCE, SETTINGS,
                            ("Invalid ctrl-color-correction-matrix '%s': 9 numbers, row by row, "
                             "or an empty text are expected. The matrix is unchanged",
                             text),
                            (NULL));
        return TRUE;
    }
    if (at_start && use_camera_ccm) {
        return TRUE;   // The camera opens with its own color correction
    }
    if (!src->_zed->isCameraSettingSupported(sl::VIDEO_SETTINGS::COLOR_CORRECTION_MATRIX)) {
        if (!use_camera_ccm) {
            GST_ELEMENT_WARNING(src, RESOURCE, SETTINGS,
                                ("This camera does not support a color correction matrix: "
                                 "ctrl-color-correction-matrix is ignored"),
                                (NULL));
        }
        return TRUE;
    }
    const sl::ERROR_CODE err =
        gst_zed_set_color_correction_matrix(*src->_zed, use_camera_ccm, coefficients);
    if (err != sl::ERROR_CODE::SUCCESS) {
        if (at_start) {
            GST_ELEMENT_ERROR(
                src, RESOURCE, FAILED,
                ("Failed to set the color correction matrix, '%s'", sl::toString(err).c_str()),
                ("%s", sl::toVerbose(err).c_str()));
            return FALSE;
        }
        GST_ELEMENT_WARNING(
            src, RESOURCE, SETTINGS,
            ("Failed to set the color correction matrix, '%s'", sl::toString(err).c_str()),
            ("%s", sl::toVerbose(err).c_str()));
        return TRUE;
    }
    GST_INFO_OBJECT(src, " * Color correction matrix: %s",
                    use_camera_ccm ? "camera default" : text);
    return TRUE;
}
#endif

// Push one setCameraSettings call to the live instance; no-op until the camera
// is open, when start() pushes the cached value instead.
#define LIVE_APPLY1(ENUM_VAL, V)                                                 \
    do {                                                                         \
        if (src->_zed && src->_zed->isOpened()) {                                \
            sl::ERROR_CODE _r = src->_zed->setCameraSettings((ENUM_VAL), (V));   \
            GST_INFO_OBJECT(src, "live-apply " #ENUM_VAL "=%d -> %s",            \
                            (int)(V), sl::toString(_r).c_str());                 \
        }                                                                        \
    } while (0)

// Push an AUTO_*_RANGE pair. The SDK silently discards ranges where min == max
// (returns SUCCESS, keeps the old range), so the band is widened to guarantee
// min < max.
#define LIVE_APPLY_RANGE(ENUM_VAL, A, B)                                         \
    do {                                                                         \
        if (src->_zed && src->_zed->isOpened()) {                                \
            int _lo = (int)(A);                                                  \
            int _hi = (int)(B);                                                  \
            if (_hi <= _lo) {                                                    \
                _hi = _lo + 1;                                                   \
            }                                                                    \
            sl::ERROR_CODE _r = src->_zed->setCameraSettings((ENUM_VAL),         \
                                                             _lo, _hi);          \
            GST_INFO_OBJECT(src, "live-apply " #ENUM_VAL "=[%d,%d] -> %s",       \
                            _lo, _hi, sl::toString(_r).c_str());                 \
        }                                                                        \
    } while (0)

void gst_zedxonesrc_set_property(GObject *object, guint property_id, const GValue *value,
                                 GParamSpec *pspec) {
    GstZedXOneSrc *src;
    const gchar *str;

    src = GST_ZED_X_ONE_SRC(object);

    GST_TRACE_OBJECT(src, "gst_zedxonesrc_set_property");

    switch (property_id) {
    case PROP_CAM_RES:
        src->_cameraResolution = g_value_get_enum(value);
        break;
    case PROP_CAM_FPS:
        src->_cameraFps = g_value_get_enum(value);
        break;
    case PROP_VERBOSE_LVL:
        src->_sdkVerboseLevel = g_value_get_int(value);
        break;
    case PROP_TIMEOUT_SEC:
        src->_camTimeout_sec = g_value_get_float(value);
        break;
    case PROP_CAM_ID:
        src->_cameraId = g_value_get_int(value);
        break;
    case PROP_CAM_SN:
        src->_cameraSN = g_value_get_int64(value);
        break;
    case PROP_SVO_FILE:
        str = g_value_get_string(value);
        g_string_assign(src->_svoFile, str);
        break;
    case PROP_STREAM_IP:
        str = g_value_get_string(value);
        g_string_assign(src->_streamIp, str);
        break;
    case PROP_STREAM_PORT:
        src->_streamPort = g_value_get_int(value);
        break;
    case PROP_OPENCV_CALIB_FILE:
        str = g_value_get_string(value);
        g_string_assign(src->_opencvCalibrationFile, str);
        break;
    case PROP_IMAGE_FLIP:
        src->_cameraImageFlip = g_value_get_boolean(value);
        break;
    case PROP_ENABLE_HDR:
        src->_enableHDR = g_value_get_boolean(value);
        break;
    case PROP_SVO_REC_ENABLE:
        src->_svoRecEnable = g_value_get_boolean(value);
        // Handle runtime recording toggle
        if (src->_zed && src->_zed->isOpened()) {
            if (src->_svoRecEnable && !src->_svoRecActive) {
                gst_zedxonesrc_start_svo_recording(src);
            } else if (!src->_svoRecEnable && src->_svoRecActive) {
                gst_zedxonesrc_stop_svo_recording(src);
            }
        }
        break;
    case PROP_SVO_REC_FILENAME:
        str = g_value_get_string(value);
        g_string_assign(src->_svoRecFilename, (str != NULL) ? str : "");
        break;
    case PROP_SVO_REC_COMPRESSION:
        src->_svoRecCompression = g_value_get_enum(value);
        break;
    case PROP_SVO_REAL_TIME:
        src->_svoRealTime = g_value_get_boolean(value);
        break;
    case PROP_COORD_UNIT:
        src->_coordUnit = g_value_get_enum(value);
        break;
    case PROP_COORD_SYS:
        src->_coordSys = g_value_get_enum(value);
        break;
    case PROP_SDK_LOG_FILE:
        str = g_value_get_string(value);
        g_string_assign(src->_sdkLogFile, str);
        break;
    case PROP_SETTINGS_PATH:
        str = g_value_get_string(value);
        g_string_assign(src->_settingsPath, str);
        break;
    case PROP_ASYNC_RECOVERY:
        src->_asyncRecovery = g_value_get_boolean(value);
        break;
    case PROP_CAMERA_RECOVERY_TIMEOUT_SEC:
        src->_cameraRecoveryTimeout_sec = g_value_get_float(value);
        break;
    case PROP_SATURATION:
        src->_saturation = g_value_get_int(value);
        LIVE_APPLY1(sl::VIDEO_SETTINGS::SATURATION, src->_saturation);
        break;
    case PROP_SHARPNESS:
        src->_sharpness = g_value_get_int(value);
        LIVE_APPLY1(sl::VIDEO_SETTINGS::SHARPNESS, src->_sharpness);
        break;
    case PROP_GAMMA:
        src->_gamma = g_value_get_int(value);
        LIVE_APPLY1(sl::VIDEO_SETTINGS::GAMMA, src->_gamma);
        break;
    case PROP_AUTO_WB:
        src->_autoWb = g_value_get_boolean(value);
        LIVE_APPLY1(sl::VIDEO_SETTINGS::WHITEBALANCE_AUTO, src->_autoWb);
        break;
    case PROP_WB_TEMP:
        src->_manualWb = g_value_get_int(value);
        if (!src->_autoWb) {
            LIVE_APPLY1(sl::VIDEO_SETTINGS::WHITEBALANCE_TEMPERATURE, src->_manualWb);
        }
        break;
    case PROP_AUTO_EXPOSURE:
        src->_autoExposure = g_value_get_boolean(value);
        // AEC_AGC is the AE/AGC master switch; it covers exposure and gain
        // together, so all three ctrl-auto-* booleans map onto it.
        LIVE_APPLY1(sl::VIDEO_SETTINGS::AEC_AGC, src->_autoExposure ? 1 : 0);
        if (src->_autoExposure) {
            LIVE_APPLY_RANGE(sl::VIDEO_SETTINGS::AUTO_EXPOSURE_TIME_RANGE,
                                src->_exposureRange_min, src->_exposureRange_max);
        } else {
            LIVE_APPLY1(sl::VIDEO_SETTINGS::EXPOSURE_TIME, src->_exposure_usec);
        }
        break;
    case PROP_EXPOSURE:
        src->_exposure_usec = g_value_get_int(value);
        // Scalar only; the cached range is left alone because the SDK drops a
        // degenerate [us, us] range and start() would replay it on reopen.
        if (!src->_autoExposure) {
            LIVE_APPLY1(sl::VIDEO_SETTINGS::EXPOSURE_TIME, src->_exposure_usec);
        }
        break;
    case PROP_EXPOSURE_RANGE_MIN:
        src->_exposureRange_min = g_value_get_int(value);
        if (src->_autoExposure) {
            LIVE_APPLY_RANGE(sl::VIDEO_SETTINGS::AUTO_EXPOSURE_TIME_RANGE,
                           src->_exposureRange_min, src->_exposureRange_max);
        }
        break;
    case PROP_EXPOSURE_RANGE_MAX:
        src->_exposureRange_max = g_value_get_int(value);
        if (src->_autoExposure) {
            LIVE_APPLY_RANGE(sl::VIDEO_SETTINGS::AUTO_EXPOSURE_TIME_RANGE,
                           src->_exposureRange_min, src->_exposureRange_max);
        }
        break;
    case PROP_EXP_COMPENSATION:
        src->_exposureCompensation = g_value_get_int(value);
        LIVE_APPLY1(sl::VIDEO_SETTINGS::EXPOSURE_COMPENSATION, src->_exposureCompensation);
        break;
    case PROP_AUTO_ANALOG_GAIN:
        src->_autoAnalogGain = g_value_get_boolean(value);
        if (src->_autoAnalogGain) {
            LIVE_APPLY_RANGE(sl::VIDEO_SETTINGS::AUTO_ANALOG_GAIN_RANGE,
                                src->_analogGainRange_min, src->_analogGainRange_max);
        } else {
            LIVE_APPLY1(sl::VIDEO_SETTINGS::ANALOG_GAIN, src->_analogGain);
        }
        break;
    case PROP_ANALOG_GAIN:
        src->_analogGain = g_value_get_int(value);
        // Scalar only; see PROP_EXPOSURE for why the range is left alone.
        if (!src->_autoAnalogGain) {
            LIVE_APPLY1(sl::VIDEO_SETTINGS::ANALOG_GAIN, src->_analogGain);
        }
        break;
    case PROP_ANALOG_GAIN_RANGE_MIN:
        src->_analogGainRange_min = g_value_get_int(value);
        if (src->_autoAnalogGain) {
            LIVE_APPLY_RANGE(sl::VIDEO_SETTINGS::AUTO_ANALOG_GAIN_RANGE,
                           src->_analogGainRange_min, src->_analogGainRange_max);
        }
        break;
    case PROP_ANALOG_GAIN_RANGE_MAX:
        src->_analogGainRange_max = g_value_get_int(value);
        if (src->_autoAnalogGain) {
            LIVE_APPLY_RANGE(sl::VIDEO_SETTINGS::AUTO_ANALOG_GAIN_RANGE,
                           src->_analogGainRange_min, src->_analogGainRange_max);
        }
        break;
    case PROP_AUTO_DIGITAL_GAIN:
        src->_autoDigitalGain = g_value_get_boolean(value);
        if (src->_autoDigitalGain) {
            LIVE_APPLY_RANGE(sl::VIDEO_SETTINGS::AUTO_DIGITAL_GAIN_RANGE,
                                src->_digitalGainRange_min, src->_digitalGainRange_max);
        } else {
            LIVE_APPLY1(sl::VIDEO_SETTINGS::DIGITAL_GAIN, src->_digitalGain);
        }
        break;
    case PROP_DIGITAL_GAIN:
        src->_digitalGain = g_value_get_int(value);
        // Scalar only; see PROP_EXPOSURE for why the range is left alone.
        if (!src->_autoDigitalGain) {
            LIVE_APPLY1(sl::VIDEO_SETTINGS::DIGITAL_GAIN, src->_digitalGain);
        }
        break;
    case PROP_DIGITAL_GAIN_RANGE_MIN:
        src->_digitalGainRange_min = g_value_get_int(value);
        if (src->_autoDigitalGain) {
            LIVE_APPLY_RANGE(sl::VIDEO_SETTINGS::AUTO_DIGITAL_GAIN_RANGE,
                           src->_digitalGainRange_min, src->_digitalGainRange_max);
        }
        break;
    case PROP_DIGITAL_GAIN_RANGE_MAX:
        src->_digitalGainRange_max = g_value_get_int(value);
        if (src->_autoDigitalGain) {
            LIVE_APPLY_RANGE(sl::VIDEO_SETTINGS::AUTO_DIGITAL_GAIN_RANGE,
                           src->_digitalGainRange_min, src->_digitalGainRange_max);
        }
        break;
    case PROP_DENOISING:
        src->_denoising = g_value_get_int(value);
        LIVE_APPLY1(sl::VIDEO_SETTINGS::DENOISING, src->_denoising);
        break;
    case PROP_OUTPUT_RECTIFIED_IMAGE:
        src->_outputRectifiedImage = g_value_get_boolean(value);
        break;
    case PROP_STREAM_TYPE:
        src->_streamType = g_value_get_enum(value);
        break;
    case PROP_COLOR_CORRECTION_MATRIX:
        str = g_value_get_string(value);
        g_string_assign(src->_colorCorrectionMatrix, str ? str : "");
#if GST_ZEDXONESRC_SDK_AT_LEAST(5, 6)
        // Applied by start() until the camera is open
        if (src->_zed && src->_zed->isOpened()) {
            gst_zedxonesrc_apply_color_correction_matrix(src, FALSE);
        }
#endif
        break;
    case PROP_IMU_SAMPLING_RATE:
        src->_imuSamplingRate = g_value_get_enum(value);
        break;
    case PROP_IMU_ACCEL_RANGE:
        src->_imuAccelRange = g_value_get_enum(value);
        break;
    case PROP_IMU_GYRO_RANGE:
        src->_imuGyroRange = g_value_get_enum(value);
        break;
    default:
        G_OBJECT_WARN_INVALID_PROPERTY_ID(object, property_id, pspec);
        break;
    }
}

void gst_zedxonesrc_get_property(GObject *object, guint property_id, GValue *value,
                                 GParamSpec *pspec) {
    GstZedXOneSrc *src;

    g_return_if_fail(GST_IS_ZED_X_ONE_SRC(object));
    src = GST_ZED_X_ONE_SRC(object);

    GST_TRACE_OBJECT(src, "gst_zedxonesrc_get_property");

    switch (property_id) {
    case PROP_CAM_RES:
        g_value_set_enum(value, src->_cameraResolution);
        break;
    case PROP_CAM_FPS:
        g_value_set_enum(value, src->_cameraFps);
        break;
    case PROP_VERBOSE_LVL:
        g_value_set_int(value, src->_sdkVerboseLevel);
        break;
    case PROP_TIMEOUT_SEC:
        g_value_set_float(value, src->_camTimeout_sec);
        break;
    case PROP_CAM_ID:
        g_value_set_int(value, src->_cameraId);
        break;
    case PROP_CAM_SN:
        g_value_set_int64(value, src->_cameraSN);
        break;
    case PROP_SVO_FILE:
        g_value_set_string(value, src->_svoFile->str);
        break;
    case PROP_STREAM_IP:
        g_value_set_string(value, src->_streamIp->str);
        break;
    case PROP_STREAM_PORT:
        g_value_set_int(value, src->_streamPort);
        break;
    case PROP_OPENCV_CALIB_FILE:
        g_value_set_string(value, src->_opencvCalibrationFile->str);
        break;
    case PROP_IMAGE_FLIP:
        g_value_set_boolean(value, src->_cameraImageFlip);
        break;
    case PROP_ENABLE_HDR:
        g_value_set_boolean(value, src->_enableHDR);
        break;
    case PROP_SVO_REC_ENABLE:
        g_value_set_boolean(value, src->_svoRecActive);   // Return actual state
        break;
    case PROP_SVO_REC_FILENAME:
        g_value_set_string(value, src->_svoRecFilename ? src->_svoRecFilename->str : "");
        break;
    case PROP_SVO_REC_COMPRESSION:
        g_value_set_enum(value, src->_svoRecCompression);
        break;
    case PROP_SVO_REAL_TIME:
        g_value_set_boolean(value, src->_svoRealTime);
        break;
    case PROP_COORD_UNIT:
        g_value_set_enum(value, src->_coordUnit);
        break;
    case PROP_COORD_SYS:
        g_value_set_enum(value, src->_coordSys);
        break;
    case PROP_SDK_LOG_FILE:
        g_value_set_string(value, src->_sdkLogFile->str);
        break;
    case PROP_SETTINGS_PATH:
        g_value_set_string(value, src->_settingsPath->str);
        break;
    case PROP_ASYNC_RECOVERY:
        g_value_set_boolean(value, src->_asyncRecovery);
        break;
    case PROP_CAMERA_RECOVERY_TIMEOUT_SEC:
        g_value_set_float(value, src->_cameraRecoveryTimeout_sec);
        break;
    case PROP_SATURATION:
        g_value_set_int(value, src->_saturation);
        break;
    case PROP_SHARPNESS:
        g_value_set_int(value, src->_sharpness);
        break;
    case PROP_GAMMA:
        g_value_set_int(value, src->_gamma);
        break;
    case PROP_AUTO_WB:
        g_value_set_boolean(value, src->_autoWb);
        break;
    case PROP_WB_TEMP:
        g_value_set_int(value, src->_manualWb);
        break;
    case PROP_AUTO_EXPOSURE:
        g_value_set_boolean(value, src->_autoExposure);
        break;
    case PROP_EXPOSURE:
        g_value_set_int(value, src->_exposure_usec);
        break;
    case PROP_EXPOSURE_RANGE_MIN:
        g_value_set_int(value, src->_exposureRange_min);
        break;
    case PROP_EXPOSURE_RANGE_MAX:
        g_value_set_int(value, src->_exposureRange_max);
        break;
    case PROP_EXP_COMPENSATION:
        g_value_set_int(value, src->_exposureCompensation);
        break;
    case PROP_AUTO_ANALOG_GAIN:
        g_value_set_boolean(value, src->_autoAnalogGain);
        break;
    case PROP_ANALOG_GAIN:
        g_value_set_int(value, src->_analogGain);
        break;
    case PROP_ANALOG_GAIN_RANGE_MIN:
        g_value_set_int(value, src->_analogGainRange_min);
        break;
    case PROP_ANALOG_GAIN_RANGE_MAX:
        g_value_set_int(value, src->_analogGainRange_max);
        break;
    case PROP_AUTO_DIGITAL_GAIN:
        g_value_set_boolean(value, src->_autoDigitalGain);
        break;
    case PROP_DIGITAL_GAIN:
        g_value_set_int(value, src->_digitalGain);
        break;
    case PROP_DIGITAL_GAIN_RANGE_MIN:
        g_value_set_int(value, src->_digitalGainRange_min);
        break;
    case PROP_DIGITAL_GAIN_RANGE_MAX:
        g_value_set_int(value, src->_digitalGainRange_max);
        break;
    case PROP_DENOISING:
        g_value_set_int(value, src->_denoising);
        break;
    case PROP_OUTPUT_RECTIFIED_IMAGE:
        g_value_set_boolean(value, src->_outputRectifiedImage);
        break;
    case PROP_STREAM_TYPE:
        g_value_set_enum(value, src->_streamType);
        break;
    case PROP_COLOR_CORRECTION_MATRIX:
        g_value_set_string(value, src->_colorCorrectionMatrix->str);
        break;
    case PROP_IMU_SAMPLING_RATE:
        g_value_set_enum(value, src->_imuSamplingRate);
        break;
    case PROP_IMU_ACCEL_RANGE:
        g_value_set_enum(value, src->_imuAccelRange);
        break;
    case PROP_IMU_GYRO_RANGE:
        g_value_set_enum(value, src->_imuGyroRange);
        break;
    default:
        G_OBJECT_WARN_INVALID_PROPERTY_ID(object, property_id, pspec);
        break;
    }
}

void gst_zedxonesrc_dispose(GObject *object) {
    GstZedXOneSrc *src;

    g_return_if_fail(GST_IS_ZED_X_ONE_SRC(object));
    src = GST_ZED_X_ONE_SRC(object);

    GST_TRACE_OBJECT(src, "gst_zedxonesrc_dispose");

    /* clean up as possible.  may be called multiple times */

    G_OBJECT_CLASS(gst_zedxonesrc_parent_class)->dispose(object);
}

void gst_zedxonesrc_finalize(GObject *object) {
    GstZedXOneSrc *src;

    g_return_if_fail(GST_IS_ZED_X_ONE_SRC(object));
    src = GST_ZED_X_ONE_SRC(object);

    GST_TRACE_OBJECT(src, "gst_zedxonesrc_finalize");

    /* clean up object here */
#ifdef SL_ENABLE_ADVANCED_CAPTURE_API
    // The wrapped raw buffers hold a reference on the element: none can be left here
    if (src->_zed && src->_zed->isOpened()) {
        src->_zed->close();
    }
    g_mutex_clear(&src->_closeLock);
#endif
    gst_zed_wait_clear(&src->_wait);

    if (src->_caps) {
        gst_caps_unref(src->_caps);
        src->_caps = NULL;
    }

    if (src->_svoRecFilename) {
        g_string_free(src->_svoRecFilename, TRUE);
    }
    if (src->_svoFile) {
        g_string_free(src->_svoFile, TRUE);
    }
    if (src->_streamIp) {
        g_string_free(src->_streamIp, TRUE);
    }
    if (src->_opencvCalibrationFile) {
        g_string_free(src->_opencvCalibrationFile, TRUE);
    }
    if (src->_sdkLogFile) {
        g_string_free(src->_sdkLogFile, TRUE);
    }
    if (src->_settingsPath) {
        g_string_free(src->_settingsPath, TRUE);
    }
    if (src->_colorCorrectionMatrix) {
        g_string_free(src->_colorCorrectionMatrix, TRUE);
    }

    G_OBJECT_CLASS(gst_zedxonesrc_parent_class)->finalize(object);
}

#ifdef SL_ENABLE_ADVANCED_CAPTURE_API
/* Helper function to check if downstream accepts NV12 NVMM caps */
static gboolean gst_zedxonesrc_downstream_accepts_nv12_nvmm(GstZedXOneSrc *src) {
    GstPad *srcpad = GST_BASE_SRC_PAD(src);
    GstCaps *peer_caps = gst_pad_peer_query_caps(srcpad, NULL);
    gboolean accepts_nv12_nvmm = FALSE;

    if (peer_caps) {
        GST_DEBUG_OBJECT(src, "Peer caps for auto-negotiation: %" GST_PTR_FORMAT, peer_caps);

        // Check if any structure has memory:NVMM feature and NV12 format
        for (guint i = 0; i < gst_caps_get_size(peer_caps); i++) {
            GstCapsFeatures *features = gst_caps_get_features(peer_caps, i);
            GstStructure *structure = gst_caps_get_structure(peer_caps, i);

            if (features && gst_caps_features_contains(features, "memory:NVMM")) {
                const gchar *format = gst_structure_get_string(structure, "format");
                if (format && g_strcmp0(format, "NV12") == 0) {
                    accepts_nv12_nvmm = TRUE;
                    GST_INFO_OBJECT(src, "Downstream accepts NV12 in NVMM memory");
                    break;
                }
                // Also check if format is not specified (accepts any)
                if (!format) {
                    accepts_nv12_nvmm = TRUE;
                    GST_INFO_OBJECT(src, "Downstream accepts NVMM memory (format unspecified)");
                    break;
                }
            }
        }
        gst_caps_unref(peer_caps);
    } else {
        GST_DEBUG_OBJECT(src, "No peer caps available for auto-negotiation");
    }

    return accepts_nv12_nvmm;
}
#endif

/* Resolve stream-type=AUTO to actual stream type based on downstream caps and SDK capability */
static void gst_zedxonesrc_resolve_stream_type(GstZedXOneSrc *src) {
    // If user explicitly set a stream type (not AUTO), use that
    if (src->_streamType != GST_ZEDXONESRC_STREAM_AUTO) {
        src->_resolvedStreamType = src->_streamType;
        GST_DEBUG_OBJECT(src, "Using explicit stream-type=%d", src->_resolvedStreamType);
        return;
    }

    // AUTO mode: prefer NV12 zero-copy if available
    GST_INFO_OBJECT(src, "stream-type=AUTO, checking downstream capabilities...");

#ifdef SL_ENABLE_ADVANCED_CAPTURE_API
    // Check if downstream accepts NV12 NVMM. The NV12 zero-copy buffers come from a live camera
    // (an SVO file or a stream has none), and the ZED X One HDR has none.
    sl::CameraOneInformation cam_info = src->_zed->getCameraInformation();
    if (cam_info.camera_model == sl::MODEL::ZED_XONE_HDR) {
        GST_INFO_OBJECT(src, "The ZED X One HDR has no NV12 zero-copy output, using BGRA");
    } else if (cam_info.input_type == sl::INPUT_TYPE::SVO ||
               cam_info.input_type == sl::INPUT_TYPE::STREAM) {
        GST_INFO_OBJECT(src, "No NV12 zero-copy output with the %s input, using BGRA",
                        sl::toString(cam_info.input_type).c_str());
    } else if (gst_zedxonesrc_downstream_accepts_nv12_nvmm(src)) {
        src->_resolvedStreamType = GST_ZEDXONESRC_RAW_NV12;
        GST_INFO_OBJECT(src, "Auto-negotiated to NV12 zero-copy (stream-type=%d)",
                        src->_resolvedStreamType);
        return;
    } else {
        GST_INFO_OBJECT(src, "Downstream does not accept NV12 NVMM, falling back to BGRA");
    }
#else
    GST_INFO_OBJECT(src, "NV12 zero-copy not available (SDK < 5.2), using BGRA");
#endif

    // Default fallback: Image in BGRA
    src->_resolvedStreamType = GST_ZEDXONESRC_STREAM_IMAGE;
    GST_INFO_OBJECT(src, "Auto-negotiated to BGRA Image (stream-type=%d)",
                    src->_resolvedStreamType);
}

static gboolean gst_zedxonesrc_calculate_caps(GstZedXOneSrc *src) {
    GST_TRACE_OBJECT(src, "gst_zedxonesrc_calculate_caps");

    // Use resolved stream type which accounts for AUTO negotiation
    gint stream_type = src->_resolvedStreamType;

    guint32 width, height;
    gint fps;
    GstVideoInfo vinfo;
    GstVideoFormat format = GST_VIDEO_FORMAT_BGRA;

#ifdef SL_ENABLE_ADVANCED_CAPTURE_API
    if (stream_type == GST_ZEDXONESRC_RAW_NV12) {
        format = GST_VIDEO_FORMAT_NV12;
    }
#endif

    if (!resol_to_w_h(static_cast<GstZedXOneSrcRes>(src->_cameraResolution), width, height)) {
        return FALSE;
    }

    fps = src->_cameraFps;

    if (format != GST_VIDEO_FORMAT_UNKNOWN) {
        gst_video_info_init(&vinfo);
        gst_video_info_set_format(&vinfo, format, width, height);
        if (src->_caps) {
            gst_caps_unref(src->_caps);
            src->_caps = NULL;
        }
        src->_outFramesize = (guint) GST_VIDEO_INFO_SIZE(&vinfo);
        vinfo.fps_n = fps;
        vinfo.fps_d = 1;
        src->_caps = gst_video_info_to_caps(&vinfo);

        if (G_UNLIKELY(!src->_caps)) {
            GST_ERROR_OBJECT(src, "Failed to create caps from video info");
            return FALSE;
        }

#ifdef SL_ENABLE_ADVANCED_CAPTURE_API
        // Add memory:NVMM feature for zero-copy NV12 mode
        if (stream_type == GST_ZEDXONESRC_RAW_NV12) {
            GstCapsFeatures *features = gst_caps_features_new("memory:NVMM", NULL);
            gst_caps_set_features(src->_caps, 0, features);
            GST_INFO_OBJECT(src, "Added memory:NVMM feature for zero-copy");
        }
#endif
    }

    gst_base_src_set_blocksize(GST_BASE_SRC(src), src->_outFramesize);
    GST_DEBUG_OBJECT(src, "Created caps %" GST_PTR_FORMAT, src->_caps);

    return TRUE;
}

static gboolean gst_zedxonesrc_start(GstBaseSrc *bsrc) {
    GstZedXOneSrc *src = GST_ZED_X_ONE_SRC(bsrc);

#if (ZED_SDK_MAJOR_VERSION < 5)
    GST_ELEMENT_ERROR(src, LIBRARY, FAILED, ("Wrong ZED SDK version. SDK v5.0 or newer required"),
                      (NULL));
    return FALSE;
#endif
    sl::ERROR_CODE ret;

    GST_TRACE_OBJECT(src, "gst_zedxonesrc_calculate_caps");

#ifdef SL_ENABLE_ADVANCED_CAPTURE_API
    g_mutex_lock(&src->_closeLock);
    if (src->_closePending) {
        GST_WARNING_OBJECT(src,
                           "Restarting while images of the previous run are still used "
                           "downstream: they are no longer valid");
        src->_zed->close();
        src->_closePending = FALSE;
    }
    g_mutex_unlock(&src->_closeLock);
#endif
    // A start that failed after open() leaves the camera open (GstBaseSrc does not call stop()),
    // and since ZED SDK 5.6 open() fails on an opened camera instead of closing it
    if (src->_zed->isOpened()) {
        GST_INFO_OBJECT(src, "Closing the camera left open by a failed start");
        // start() starts the SVO recording before steps that can still fail
        gst_zedxonesrc_stop_svo_recording(src);
        src->_zed->close();
    }

    // ----> Set init parameters
    sl::InitParametersOne init_params;

    GST_INFO("CAMERA INITIALIZATION PARAMETERS");

    if (src->_svoFile->len != 0) {
        init_params.input.setFromSVOFile(sl::String(src->_svoFile->str));
        init_params.svo_real_time_mode = src->_svoRealTime;
        GST_INFO(" * Input SVO file: %s", src->_svoFile->str);
        GST_INFO(" * SVO real time mode: %s", (init_params.svo_real_time_mode ? "TRUE" : "FALSE"));
    } else if (src->_cameraSN != 0) {
        init_params.input.setFromSerialNumber(static_cast<unsigned int>(src->_cameraSN));
        GST_INFO(" * Input Serial Number: %u", static_cast<unsigned int>(src->_cameraSN));
    } else if (src->_cameraId != -1) {
        init_params.input.setFromCameraID(src->_cameraId);
        GST_INFO(" * Input Camera ID: %d", src->_cameraId);
    } else if (src->_streamIp->len != 0) {
        init_params.input.setFromStream(sl::String(src->_streamIp->str), src->_streamPort);
        GST_INFO(" * Input Stream: %s:%d", src->_streamIp->str, src->_streamPort);
    }

    switch (src->_cameraResolution) {
    case GST_ZEDXONESRC_SVGA:
        init_params.camera_resolution = sl::RESOLUTION::SVGA;
        break;
    case GST_ZEDXONESRC_1080P:
        init_params.camera_resolution = sl::RESOLUTION::HD1080;
        break;
    case GST_ZEDXONESRC_1200P:
        init_params.camera_resolution = sl::RESOLUTION::HD1200;
        break;
    case GST_ZEDXONESRC_QHDPLUS:
        init_params.camera_resolution = sl::RESOLUTION::QHDPLUS;
        break;
    case GST_ZEDXONESRC_4K:
        init_params.camera_resolution = sl::RESOLUTION::HD4K;
        break;
    case GST_ZEDXONESRC_HD1536:
        init_params.camera_resolution = sl::RESOLUTION::HD1536;
        break;
#if GST_ZEDXONESRC_SDK_AT_LEAST(5, 3)
    case GST_ZEDXONESRC_XVGA:
        init_params.camera_resolution = sl::RESOLUTION::XVGA;
        break;
    case GST_ZEDXONESRC_TXGA:
        init_params.camera_resolution = sl::RESOLUTION::TXGA;
        break;
#endif
    default:
        GST_ELEMENT_ERROR(src, RESOURCE, NOT_FOUND, ("Failed to set camera resolution"), (NULL));
        return FALSE;
    }

    GST_INFO(" * Camera resolution: %s", sl::toString(init_params.camera_resolution).c_str());
    init_params.camera_fps = src->_cameraFps;
    GST_INFO(" * Camera FPS: %d", init_params.camera_fps);

    init_params.sdk_verbose = src->_sdkVerboseLevel;
    GST_INFO(" * SDK verbose level: %d", init_params.sdk_verbose);

    init_params.sdk_verbose_log_file = sl::String(src->_sdkLogFile->str);
    GST_INFO(" * SDK verbose log file: %s", init_params.sdk_verbose_log_file.c_str());

    init_params.camera_image_flip =
        (src->_cameraImageFlip ? sl::FLIP_MODE::ON : sl::FLIP_MODE::OFF);
    GST_INFO(" * Camera flipped: %s", (init_params.camera_image_flip ? "TRUE" : "FALSE"));

    init_params.enable_hdr = src->_enableHDR;
    GST_INFO(" * Enable HDR: %s", (init_params.enable_hdr ? "TRUE" : "FALSE"));

    sl::String opencv_calibration_file(src->_opencvCalibrationFile->str);
    init_params.optional_opencv_calibration_file = opencv_calibration_file;
    GST_INFO(" * OpenCV calib file: %s", init_params.optional_opencv_calibration_file.c_str());

    init_params.coordinate_units = static_cast<sl::UNIT>(src->_coordUnit);
    GST_INFO(" * Coordinate units: %s", sl::toString(init_params.coordinate_units).c_str());

    init_params.coordinate_system = static_cast<sl::COORDINATE_SYSTEM>(src->_coordSys);
    GST_INFO(" * Coordinate system: %s", sl::toString(init_params.coordinate_system).c_str());

    init_params.optional_settings_path = sl::String(src->_settingsPath->str);
    GST_INFO(" * Optional settings path: %s", init_params.optional_settings_path.c_str());

    init_params.async_grab_camera_recovery = src->_asyncRecovery;
    GST_INFO(" * Async grab camera recovery: %s",
             (init_params.async_grab_camera_recovery ? "TRUE" : "FALSE"));

#if GST_ZEDXONESRC_SDK_AT_LEAST(5, 6)
    init_params.imu_sampling_rate = static_cast<sl::IMU_SAMPLING_RATE>(src->_imuSamplingRate);
    GST_INFO(" * IMU sampling rate: %s", sl::toString(init_params.imu_sampling_rate).c_str());
    init_params.imu_accelerometer_range = static_cast<sl::ACCELEROMETER_RANGE>(src->_imuAccelRange);
    GST_INFO(" * IMU accelerometer range: %s",
             sl::toString(init_params.imu_accelerometer_range).c_str());
    init_params.imu_gyroscope_range = static_cast<sl::GYROSCOPE_RANGE>(src->_imuGyroRange);
    GST_INFO(" * IMU gyroscope range: %s", sl::toString(init_params.imu_gyroscope_range).c_str());
#endif
    // <---- Set init parameters

#if GST_ZEDXONESRC_SDK_AT_LEAST(5, 6)
    // Checked before opening the camera, applied once it is open
    {
        gboolean use_camera_ccm = TRUE;
        float coefficients[GST_ZED_CCM_SIZE];
        if (!gst_zed_parse_color_correction_matrix(src->_colorCorrectionMatrix->str,
                                                   &use_camera_ccm, coefficients)) {
            GST_ELEMENT_ERROR(src, RESOURCE, SETTINGS,
                              ("Invalid ctrl-color-correction-matrix '%s': 9 numbers, row by row, "
                               "or an empty text are expected",
                               src->_colorCorrectionMatrix->str),
                              (NULL));
            return FALSE;
        }
    }
#endif

    // ----> Open camera
    ret = src->_zed->open(init_params);

    if (ret == sl::ERROR_CODE::INVALID_RESOLUTION) {
        GST_ELEMENT_ERROR(src, RESOURCE, SETTINGS,
                          ("Failed to open camera, '%s': the camera does not support this "
                           "camera-resolution (the ZED X One HDR uses HD1536, XVGA or TXGA)",
                           sl::toString(ret).c_str()),
                          (NULL));
        return FALSE;
    } else if (ret > sl::ERROR_CODE::SUCCESS) {
        GST_ELEMENT_ERROR(src, RESOURCE, NOT_FOUND,
                          ("Failed to open camera, '%s' - %s", sl::toString(ret).c_str(),
                           sl::toVerbose(ret).c_str()),
                          (NULL));
        return FALSE;
    } else if (ret < sl::ERROR_CODE::SUCCESS) {
        GST_ELEMENT_WARNING(src, RESOURCE, SETTINGS,
                            ("The camera opened with a warning, '%s' - %s",
                             sl::toString(ret).c_str(), sl::toVerbose(ret).c_str()),
                            (NULL));
    }

#if GST_ZEDXONESRC_SDK_AT_LEAST(5, 6)
    // The IMU configuration in use: a camera or a ZED X driver that does not support the requested
    // one keeps its default
    if (src->_imuSamplingRate != 0 || src->_imuAccelRange != 0 || src->_imuGyroRange != 0) {
        auto sensors_conf = src->_zed->getCameraInformation().sensors_configuration;
        if (sensors_conf.isSensorAvailable(sl::SENSOR_TYPE::GYROSCOPE)) {
            GST_INFO_OBJECT(src,
                            " * IMU in use: %g Hz, accelerometer +/-%g m/s2, gyroscope +/-%g deg/s",
                            sensors_conf.gyroscope_parameters.sampling_rate,
                            sensors_conf.accelerometer_parameters.range.y,
                            sensors_conf.gyroscope_parameters.range.y);
        } else {
            GST_INFO_OBJECT(src, " * IMU in use: none");
        }
    }
#endif
    // <---- Open camera

    // Check FPS
    src->_realFps = static_cast<int>(src->_zed->getCameraInformation().camera_configuration.fps);
    if (src->_realFps != src->_cameraFps) {
        GST_WARNING("Camera FPS set to %d, but real FPS is %d", src->_cameraFps, src->_realFps);
    }

    // ----> Get default camera control values for debug
    GST_INFO("CAMERA CONTROLS");
    const sl::VIDEO_SETTINGS debug_settings[] = {
        sl::VIDEO_SETTINGS::SATURATION,     sl::VIDEO_SETTINGS::SHARPNESS,
        sl::VIDEO_SETTINGS::GAMMA,          sl::VIDEO_SETTINGS::WHITEBALANCE_AUTO,
        sl::VIDEO_SETTINGS::WHITEBALANCE_TEMPERATURE, sl::VIDEO_SETTINGS::EXPOSURE_TIME,
        sl::VIDEO_SETTINGS::EXPOSURE_COMPENSATION, sl::VIDEO_SETTINGS::ANALOG_GAIN,
        sl::VIDEO_SETTINGS::DIGITAL_GAIN,   sl::VIDEO_SETTINGS::DENOISING};
    for (sl::VIDEO_SETTINGS setting : debug_settings) {
        int value;
        if (src->_zed->isCameraSettingSupported(setting) &&
            src->_zed->getCameraSettings(setting, value) == sl::ERROR_CODE::SUCCESS) {
            GST_DEBUG(" * Default %s: %d", sl::toString(setting).c_str(), value);
        }
    }
    const sl::VIDEO_SETTINGS debug_ranges[] = {sl::VIDEO_SETTINGS::AUTO_EXPOSURE_TIME_RANGE,
                                               sl::VIDEO_SETTINGS::AUTO_ANALOG_GAIN_RANGE,
                                               sl::VIDEO_SETTINGS::AUTO_DIGITAL_GAIN_RANGE};
    for (sl::VIDEO_SETTINGS setting : debug_ranges) {
        int val_min, val_max;
        if (src->_zed->isCameraSettingSupported(setting) &&
            src->_zed->getCameraSettings(setting, val_min, val_max) == sl::ERROR_CODE::SUCCESS) {
            GST_DEBUG(" * Default %s: [%d,%d]", sl::toString(setting).c_str(), val_min, val_max);
        }
    }
    // <---- Get default camera control values for debug

    // ----> Camera Controls
    GST_INFO("CAMERA CONTROLS");

    // The settings that the camera does not provide (the auto ranges of the ZED X One HDR, all
    // of them with an SVO) are skipped instead of failing the start
    auto supported = [src](sl::VIDEO_SETTINGS setting) {
        if (src->_zed->isCameraSettingSupported(setting)) {
            return true;
        }
        GST_INFO(" * %s: not supported by this camera, skipped", sl::toString(setting).c_str());
        return false;
    };
    auto check_ret = [src](sl::VIDEO_SETTINGS setting, sl::ERROR_CODE err) {
        if (err != sl::ERROR_CODE::SUCCESS) {
            GST_ELEMENT_ERROR(src, RESOURCE, FAILED,
                              ("Failed to set %s, '%s'", sl::toString(setting).c_str(),
                               sl::toString(err).c_str()),
                              (NULL));
            return false;
        }
        return true;
    };
    auto apply = [&](sl::VIDEO_SETTINGS setting, int value) {
        return !supported(setting) ||
               check_ret(setting, src->_zed->setCameraSettings(setting, value));
    };
    auto apply_range = [&](sl::VIDEO_SETTINGS setting, int min, int max) {
        return !supported(setting) ||
               check_ret(setting, src->_zed->setCameraSettings(setting, min, max));
    };

    if (!apply(sl::VIDEO_SETTINGS::SATURATION, src->_saturation))
        return FALSE;
    GST_INFO(" * Saturation: %d", src->_saturation);
    if (!apply(sl::VIDEO_SETTINGS::SHARPNESS, src->_sharpness))
        return FALSE;
    GST_INFO(" * Sharpness: %d", src->_sharpness);
    if (!apply(sl::VIDEO_SETTINGS::GAMMA, src->_gamma))
        return FALSE;
    GST_INFO(" * Gamma: %d", src->_gamma);
    if (!apply(sl::VIDEO_SETTINGS::WHITEBALANCE_AUTO, src->_autoWb))
        return FALSE;
    GST_INFO(" * White balance auto: %s", (src->_autoWb ? "TRUE" : "FALSE"));
    if (!src->_autoWb) {
        if (!apply(sl::VIDEO_SETTINGS::WHITEBALANCE_TEMPERATURE, src->_manualWb))
            return FALSE;
        GST_INFO(" * White balance temperature: %d", src->_manualWb);
    }

    // Set the AE/AGC master switch at open time so the camera starts in the
    // mode the properties describe.
    if (!apply(sl::VIDEO_SETTINGS::AEC_AGC, src->_autoExposure ? 1 : 0))
        return FALSE;
    GST_INFO(" * Auto Exposure (AEC_AGC): %s", src->_autoExposure ? "TRUE" : "FALSE");

    if (!src->_autoExposure) {
        if (!apply(sl::VIDEO_SETTINGS::EXPOSURE_TIME, src->_exposure_usec))
            return FALSE;
        GST_INFO(" * Exposure time: %d", src->_exposure_usec);
        // The cached range is deliberately not collapsed onto this value; that
        // would clamp AE to a single value when auto is re-enabled.
    }
    // Clamp the ceiling to the frame interval, keeping min < max.
    src->_exposureRange_max = std::min(src->_exposureRange_max, 1000000 / src->_realFps);
    if (src->_exposureRange_max <= src->_exposureRange_min)
        src->_exposureRange_max = src->_exposureRange_min + 1;
    // Only meaningful while AE is running.
    if (src->_autoExposure) {
        if (!apply_range(sl::VIDEO_SETTINGS::AUTO_EXPOSURE_TIME_RANGE, src->_exposureRange_min,
                         src->_exposureRange_max))
            return FALSE;
        GST_INFO(" * Auto Exposure range: [%d,%d]", src->_exposureRange_min,
                 src->_exposureRange_max);
    }
    if (!apply(sl::VIDEO_SETTINGS::EXPOSURE_COMPENSATION, src->_exposureCompensation))
        return FALSE;
    GST_INFO(" * Exposure compensation: %d", src->_exposureCompensation);

    // Analog gain: scalar in manual, range in auto.
    if (src->_autoAnalogGain) {
        if (src->_analogGainRange_max <= src->_analogGainRange_min)
            src->_analogGainRange_max = src->_analogGainRange_min + 1;
        if (!apply_range(sl::VIDEO_SETTINGS::AUTO_ANALOG_GAIN_RANGE, src->_analogGainRange_min,
                         src->_analogGainRange_max))
            return FALSE;
        GST_INFO(" * Auto Analog Gain range: [%d,%d]", src->_analogGainRange_min,
                 src->_analogGainRange_max);
    } else {
        if (!apply(sl::VIDEO_SETTINGS::ANALOG_GAIN, src->_analogGain))
            return FALSE;
        GST_INFO(" * Analog Gain: %d (auto OFF)", src->_analogGain);
    }

    // Digital gain: same treatment.
    if (src->_autoDigitalGain) {
        if (src->_digitalGainRange_max <= src->_digitalGainRange_min)
            src->_digitalGainRange_max = src->_digitalGainRange_min + 1;
        if (!apply_range(sl::VIDEO_SETTINGS::AUTO_DIGITAL_GAIN_RANGE, src->_digitalGainRange_min,
                         src->_digitalGainRange_max))
            return FALSE;
        GST_INFO(" * Auto Digital Gain range: [%d,%d]", src->_digitalGainRange_min,
                 src->_digitalGainRange_max);
    } else {
        if (!apply(sl::VIDEO_SETTINGS::DIGITAL_GAIN, src->_digitalGain))
            return FALSE;
        GST_INFO(" * Digital Gain: %d (auto OFF)", src->_digitalGain);
    }

    if (!apply(sl::VIDEO_SETTINGS::DENOISING, src->_denoising))
        return FALSE;
    GST_INFO(" * Denoising: %d", src->_denoising);
#if GST_ZEDXONESRC_SDK_AT_LEAST(5, 6)
    if (!gst_zedxonesrc_apply_color_correction_matrix(src, TRUE))
        return FALSE;
#endif
    // <---- Camera Controls

    // ----> Deferred SVO recording start
    // When svo-recording-enable=true is set before pipeline start,
    // the camera is not yet open so set_property only stores the flag.
    // Now that the camera is open, actually start recording.
    if (src->_svoRecEnable && !src->_svoRecActive) {
        if (!gst_zedxonesrc_start_svo_recording(src)) {
            GST_ELEMENT_ERROR(src, RESOURCE, FAILED,
                              ("SVO recording was requested but failed to start"), (NULL));
            return FALSE;
        }
    }
    // <---- Deferred SVO recording start

    // Resolve stream type (AUTO -> actual type based on downstream caps)
    gst_zedxonesrc_resolve_stream_type(src);

#ifdef SL_ENABLE_ADVANCED_CAPTURE_API
    if (src->_resolvedStreamType == GST_ZEDXONESRC_RAW_NV12) {
        sl::CameraOneInformation cam_info = src->_zed->getCameraInformation();
        const char *no_nv12 = NULL;
        if (cam_info.camera_model == sl::MODEL::ZED_XONE_HDR) {
            no_nv12 = "The ZED X One HDR does not provide NV12 zero-copy images";
        } else if (cam_info.input_type == sl::INPUT_TYPE::SVO ||
                   cam_info.input_type == sl::INPUT_TYPE::STREAM) {
            no_nv12 = "NV12 zero-copy images are only available from a live camera, not from an "
                      "SVO file or a stream";
        }
        if (no_nv12) {
            GST_ELEMENT_ERROR(src, RESOURCE, SETTINGS,
                              ("%s, use stream-type=0 (BGRA) or -1 (Auto)", no_nv12), (NULL));
            return FALSE;
        }
    }
#endif

    if (!gst_zedxonesrc_calculate_caps(src)) {
        return FALSE;
    }

    return TRUE;
}

static gboolean gst_zedxonesrc_stop(GstBaseSrc *bsrc) {
    GstZedXOneSrc *src = GST_ZED_X_ONE_SRC(bsrc);

    GST_TRACE_OBJECT(src, "gst_zedxonesrc_stop");

    // Stop SVO recording if active
    gst_zedxonesrc_stop_svo_recording(src);

    gst_zedxonesrc_reset(src);

    return TRUE;
}

static GstCaps *gst_zedxonesrc_get_caps(GstBaseSrc *bsrc, GstCaps *filter) {
    GstZedXOneSrc *src = GST_ZED_X_ONE_SRC(bsrc);
    GstCaps *caps;

    if (src->_caps) {
        caps = gst_caps_copy(src->_caps);
    } else {
        caps = gst_pad_get_pad_template_caps(GST_BASE_SRC_PAD(src));
    }

    GST_DEBUG_OBJECT(src, "The caps before filtering are %" GST_PTR_FORMAT, caps);

    if (filter && caps) {
        GstCaps *tmp = gst_caps_intersect(caps, filter);
        gst_caps_unref(caps);
        caps = tmp;
    }

    GST_DEBUG_OBJECT(src, "The caps after filtering are %" GST_PTR_FORMAT, caps);

    return caps;
}

static gboolean gst_zedxonesrc_set_caps(GstBaseSrc *bsrc, GstCaps *caps) {
    GstZedXOneSrc *src = GST_ZED_X_ONE_SRC(bsrc);
    GST_TRACE_OBJECT(src, "gst_zedxonesrc_set_caps");

    if (G_UNLIKELY(!caps || gst_caps_is_empty(caps))) {
        GST_ERROR_OBJECT(src, "set_caps called with NULL or empty caps");
        return FALSE;
    }

    GstVideoInfo vinfo;

    GST_DEBUG_OBJECT(src, "The caps being set are %" GST_PTR_FORMAT, caps);

    if (!gst_video_info_from_caps(&vinfo, caps)) {
        goto unsupported_caps;
    }

    if (GST_VIDEO_INFO_FORMAT(&vinfo) == GST_VIDEO_FORMAT_UNKNOWN) {
        goto unsupported_caps;
    }

    return TRUE;

unsupported_caps:
    GST_ERROR_OBJECT(src, "Unsupported caps: %" GST_PTR_FORMAT, caps);
    return FALSE;
}

static gboolean gst_zedxonesrc_negotiate(GstBaseSrc *bsrc) {
    GstZedXOneSrc *src = GST_ZED_X_ONE_SRC(bsrc);

    /* Caps are pre-computed in start() via calculate_caps().
     * Skip the default negotiate which does gst_pad_peer_query_caps()
     * that triggers spurious GStreamer-CRITICAL warnings from
     * downstream elements (autovideoconvert/nvvidconv) during their
     * internal candidate probing. */
    if (src->_caps && gst_caps_is_fixed(src->_caps)) {
        GST_DEBUG_OBJECT(src, "Using pre-computed caps: %" GST_PTR_FORMAT, src->_caps);
        return gst_base_src_set_caps(bsrc, src->_caps);
    }

    return GST_BASE_SRC_CLASS(gst_zedxonesrc_parent_class)->negotiate(bsrc);
}

static gboolean gst_zedxonesrc_unlock(GstBaseSrc *bsrc) {
    GstZedXOneSrc *src = GST_ZED_X_ONE_SRC(bsrc);

    GST_TRACE_OBJECT(src, "gst_zedxonesrc_unlock");

    // Wakes up create() if it waits for a camera restart
    gst_zed_wait_unlock(&src->_wait);

    return TRUE;
}

static gboolean gst_zedxonesrc_unlock_stop(GstBaseSrc *bsrc) {
    GstZedXOneSrc *src = GST_ZED_X_ONE_SRC(bsrc);

    GST_TRACE_OBJECT(src, "gst_zedxonesrc_unlock_stop");

    gst_zed_wait_unlock_stop(&src->_wait);

    return TRUE;
}

static gboolean gst_zedxonesrc_query(GstBaseSrc *bsrc, GstQuery *query) {
    GstZedXOneSrc *src = GST_ZED_X_ONE_SRC(bsrc);
    gboolean res = FALSE;

    switch (GST_QUERY_TYPE(query)) {
    case GST_QUERY_LATENCY: {
        GstClockTime min_latency, max_latency;

        if (!src->_isStarted || src->_cameraFps == 0) {
            GST_DEBUG_OBJECT(src, "Latency query before started, returning FALSE");
            return FALSE;
        }

        // Latency is one frame duration
        min_latency = gst_util_uint64_scale_int(GST_SECOND, 1, src->_cameraFps);
        max_latency = min_latency;

        GST_DEBUG_OBJECT(src, "Reporting latency: min %" GST_TIME_FORMAT ", max %" GST_TIME_FORMAT,
                         GST_TIME_ARGS(min_latency), GST_TIME_ARGS(max_latency));

        gst_query_set_latency(query, TRUE, min_latency, max_latency);
        res = TRUE;
        break;
    }
    default:
        res = GST_BASE_SRC_CLASS(gst_zedxonesrc_parent_class)->query(bsrc, query);
        break;
    }

    return res;
}

/* Camera timestamps of the grabbed image */
static void gst_zedxonesrc_set_meta_timestamps(GstZedXOneSrc *src, GstZedSrcMeta *meta,
                                               sl::MODEL camera_model) {
    if (!meta) {
        return;
    }

    meta->image_timestamp_ns = src->_zed->getTimestamp(sl::TIME_REFERENCE::IMAGE).getNanoseconds();
#if GST_ZEDXONESRC_SDK_AT_LEAST(5, 5)
    // The ZED X One HDR reports no per-frame exposure: the SDK would only return 0 and log a warning
    if (camera_model != sl::MODEL::ZED_XONE_HDR) {
        meta->center_of_exposure_timestamp_ns =
            src->_zed->getTimestamp(sl::TIME_REFERENCE::IMAGE_CENTER_OF_EXPOSURE).getNanoseconds();
    }
#else
    (void) camera_model;
#endif
}

#ifdef SL_ENABLE_ADVANCED_CAPTURE_API
typedef struct {
    GstZedXOneSrc *src;
    sl::RawBuffer *raw;
} RawBufferWrappedCtx;

/* Callback to release the RawBuffer when GstBuffer is unreffed. Closes the camera if it was
 * stopped while this buffer was still in use */
static void raw_buffer_destroy_notify(gpointer data) {
    RawBufferWrappedCtx *ctx = static_cast<RawBufferWrappedCtx *>(data);
    GstZedXOneSrc *src = ctx->src;

    delete ctx->raw;

    if (g_atomic_int_dec_and_test(&src->_rawBuffersInUse)) {
        g_mutex_lock(&src->_closeLock);
        if (src->_closePending && g_atomic_int_get(&src->_rawBuffersInUse) == 0) {
            src->_zed->close();
            src->_closePending = FALSE;
        }
        g_mutex_unlock(&src->_closeLock);
    }

    gst_object_unref(src);
    g_free(ctx);
}

/* Create function for zero-copy NV12 mode */
static GstFlowReturn gst_zedxonesrc_create(GstPushSrc *psrc, GstBuffer **outbuf) {
    GstZedXOneSrc *src = GST_ZED_X_ONE_SRC(psrc);

    // Use resolved stream type which accounts for AUTO negotiation
    gint stream_type = src->_resolvedStreamType;

    // For non-NVMM modes, allocate buffer ourselves and call fill() directly.
    // We must NOT delegate to parent->create() because when both create and
    // fill vmethods are set on the class, the parent's default create()
    // crashes during buffer allocation (SIGSEGV).
    if (stream_type != GST_ZEDXONESRC_RAW_NV12) {
        GstBuffer *buf;
        GstFlowReturn ret;
        GstBaseSrc *basesrc = GST_BASE_SRC(psrc);
        GstBufferPool *pool;

        // Try to use buffer pool if available
        pool = gst_base_src_get_buffer_pool(basesrc);
        if (pool) {
            ret = gst_buffer_pool_acquire_buffer(pool, &buf, NULL);
            gst_object_unref(pool);
        } else {
            // Allocate buffer directly using the pre-computed frame size
            buf = gst_buffer_new_allocate(NULL, src->_outFramesize, NULL);
            ret = (buf != NULL) ? GST_FLOW_OK : GST_FLOW_ERROR;
        }

        if (ret != GST_FLOW_OK || buf == NULL) {
            GST_ERROR_OBJECT(src, "Failed to allocate buffer (framesize=%u)", src->_outFramesize);
            return GST_FLOW_ERROR;
        }

        // Fill the buffer using our fill function
        ret = gst_zedxonesrc_fill(psrc, buf);
        if (ret != GST_FLOW_OK) {
            gst_buffer_unref(buf);
            return ret;
        }

        *outbuf = buf;
        return GST_FLOW_OK;
    }

    GST_TRACE_OBJECT(src, "gst_zedxonesrc_create (NVMM zero-copy)");

    sl::ERROR_CODE ret;
    GstClock *clock = nullptr;
    GstClockTime clock_time = GST_CLOCK_TIME_NONE;
    const guint unlock_count = gst_zed_wait_get_unlock_count(&src->_wait);

    // Acquisition start time
    if (!src->_isStarted) {
        GstClock *start_clock = gst_element_get_clock(GST_ELEMENT(src));
        if (start_clock) {
            src->_acqStartTime = gst_clock_get_time(start_clock);
            gst_object_unref(start_clock);
        }
        src->_isStarted = TRUE;
    }

    sl::RawBuffer *raw_buffer = NULL;
    for (;;) {
        // Grab frame
        GstFlowReturn flow_ret =
            gst_zed_grab(GST_ELEMENT(src), &src->_wait, unlock_count,
                         src->_cameraRecoveryTimeout_sec, [src]() { return src->_zed->grab(); });
        if (flow_ret != GST_FLOW_OK) {
            return flow_ret;
        }

        // Get clock for timestamp
        clock = gst_element_get_clock(GST_ELEMENT(src));
        if (clock) {
            clock_time = gst_clock_get_time(clock);
            gst_object_unref(clock);
        }

        // Retrieve RawBuffer - allocate on heap for GstBuffer lifecycle
        raw_buffer = new sl::RawBuffer();
        ret = src->_zed->retrieveImage(*raw_buffer);
        if (ret == sl::ERROR_CODE::SUCCESS) {
            break;
        }
        delete raw_buffer;
        raw_buffer = NULL;
        if (!gst_zed_is_restarting(ret)) {
            GST_ELEMENT_ERROR(src, RESOURCE, FAILED,
                              ("Failed to retrieve RawBuffer: '%s'", sl::toString(ret).c_str()),
                              (NULL));
            return GST_FLOW_ERROR;
        }
        // The camera started to restart after grab(): wait for it as grab() does
    }

    // Get NvBufSurface
    NvBufSurface *nvbuf = static_cast<NvBufSurface *>(raw_buffer->getRawBuffer());
    if (!nvbuf) {
        GST_ELEMENT_ERROR(src, RESOURCE, FAILED, ("RawBuffer returned null NvBufSurface"), (NULL));
        delete raw_buffer;
        return GST_FLOW_ERROR;
    }

    if (nvbuf->numFilled == 0) {
        GST_ELEMENT_ERROR(src, RESOURCE, FAILED, ("NvBufSurface has no filled surfaces"), (NULL));
        delete raw_buffer;
        return GST_FLOW_ERROR;
    }

    // Log buffer info
    NvBufSurfaceParams *params = &nvbuf->surfaceList[0];
    GST_DEBUG_OBJECT(src, "NvBufSurface: %p, FD: %ld, size: %d, memType: %d, format: %d", nvbuf,
                     params->bufferDesc, params->dataSize, nvbuf->memType, params->colorFormat);

    // Create GstBuffer wrapping the NvBufSurface pointer directly
    RawBufferWrappedCtx *ctx = g_new0(RawBufferWrappedCtx, 1);
    ctx->src = GST_ZED_X_ONE_SRC(gst_object_ref(src));
    ctx->raw = raw_buffer;
    g_atomic_int_inc(&src->_rawBuffersInUse);
    GstBuffer *buf =
        gst_buffer_new_wrapped_full(GST_MEMORY_FLAG_READONLY, nvbuf, sizeof(NvBufSurface), 0,
                                    sizeof(NvBufSurface), ctx, raw_buffer_destroy_notify);

    // ----> Info metadata
    sl::CameraOneInformation cam_info = src->_zed->getCameraInformation();
    ZedInfo info;
    info.cam_model = (gint) cam_info.camera_model;
    info.stream_type = src->_resolvedStreamType;
    info.grab_single_frame_width = cam_info.camera_configuration.resolution.width;
    info.grab_single_frame_height = cam_info.camera_configuration.resolution.height;

    // ----> Sensors metadata
    ZedSensors sens;
    sens.sens_avail = TRUE;
    sl::SensorsData sens_data;
    src->_zed->getSensorsData(sens_data, sl::TIME_REFERENCE::IMAGE);

    sens.imu.imu_avail = TRUE;
#if GST_ZEDXONESRC_SDK_AT_LEAST(5, 6)
    // With imu-sampling-rate=OFF, the camera is opened without its IMU
    if (src->_imuSamplingRate == GST_ZEDXONESRC_IMU_RATE_OFF &&
        !cam_info.sensors_configuration.isSensorAvailable(sl::SENSOR_TYPE::GYROSCOPE)) {
        sens.imu.imu_avail = FALSE;
    }
#endif
    sens.imu.acc[0] = sens_data.imu.linear_acceleration.x;
    sens.imu.acc[1] = sens_data.imu.linear_acceleration.y;
    sens.imu.acc[2] = sens_data.imu.linear_acceleration.z;
    sens.imu.gyro[0] = sens_data.imu.angular_velocity.x;
    sens.imu.gyro[1] = sens_data.imu.angular_velocity.y;
    sens.imu.gyro[2] = sens_data.imu.angular_velocity.z;

    float temp;
    sens_data.temperature.get(sl::SensorsData::TemperatureData::SENSOR_LOCATION::IMU, temp);
    sens.temp.temp_avail = sens.imu.imu_avail;   // The temperature of the IMU
    sens.temp.temp_cam_left = temp;
    sens.temp.temp_cam_right = temp;

    sens.mag.mag_avail = FALSE;
    sens.env.env_avail = FALSE;

    // ----> Positional Tracking metadata
    ZedPose pose;
    pose.pose_avail = FALSE;
    pose.pos_tracking_state = static_cast<int>(sl::POSITIONAL_TRACKING_STATE::OFF);
    pose.pos[0] = 0.0;
    pose.pos[1] = 0.0;
    pose.pos[2] = 0.0;
    pose.orient[0] = 0.0;
    pose.orient[1] = 0.0;
    pose.orient[2] = 0.0;

    // ----> Timestamp meta-data
    if (GST_CLOCK_TIME_IS_VALID(clock_time)) {
        GST_BUFFER_TIMESTAMP(buf) =
            GST_CLOCK_DIFF(gst_element_get_base_time(GST_ELEMENT(src)), clock_time);
        GST_BUFFER_DTS(buf) = GST_BUFFER_TIMESTAMP(buf);
    } else {
        GST_WARNING_OBJECT(src, "No pipeline clock available, buffer will have no timestamp");
        GST_BUFFER_TIMESTAMP(buf) = GST_CLOCK_TIME_NONE;
        GST_BUFFER_DTS(buf) = GST_CLOCK_TIME_NONE;
    }
    GST_BUFFER_OFFSET(buf) = src->_bufferIndex++;

    guint64 offset = GST_BUFFER_OFFSET(buf);
    GstZedSrcMeta *meta =
        gst_buffer_add_zed_src_meta(buf, info, pose, sens, false, 0, NULL, offset);
    gst_zedxonesrc_set_meta_timestamps(src, meta, cam_info.camera_model);

    if (gst_zed_wait_is_unlocked(&src->_wait, unlock_count)) {
        gst_buffer_unref(buf);
        return GST_FLOW_FLUSHING;
    }

    *outbuf = buf;
    return GST_FLOW_OK;
}
#endif

static GstFlowReturn gst_zedxonesrc_fill(GstPushSrc *psrc, GstBuffer *buf) {
    GstZedXOneSrc *src = GST_ZED_X_ONE_SRC(psrc);

    GST_TRACE_OBJECT(src, "gst_zedxonesrc_fill");

    sl::ERROR_CODE ret;
    GstMapInfo minfo;
    GstClock *clock;
    GstClockTime clock_time;
    const guint unlock_count = gst_zed_wait_get_unlock_count(&src->_wait);

    if (!src->_isStarted) {
        GstClock *start_clock = gst_element_get_clock(GST_ELEMENT(src));
        if (start_clock) {
            src->_acqStartTime = gst_clock_get_time(start_clock);
            gst_object_unref(start_clock);
        } else {
            src->_acqStartTime = GST_CLOCK_TIME_NONE;
        }
        src->_isStarted = TRUE;
    }

    // ZED Mats
    sl::Mat img;
    const sl::VIEW view_type =
        src->_outputRectifiedImage ? sl::VIEW::LEFT : sl::VIEW::LEFT_UNRECTIFIED;

    for (;;) {
        // ----> ZED grab
        GST_TRACE(" Data Grabbing");
        GstFlowReturn flow_ret =
            gst_zed_grab(GST_ELEMENT(src), &src->_wait, unlock_count,
                         src->_cameraRecoveryTimeout_sec, [src]() { return src->_zed->grab(); });
        if (flow_ret != GST_FLOW_OK) {
            return flow_ret;
        }
        // <---- ZED grab

        // ----> Clock update
        GST_TRACE("Clock update");
        clock = gst_element_get_clock(GST_ELEMENT(src));
        if (clock) {
            clock_time = gst_clock_get_time(clock);
            gst_object_unref(clock);
        } else {
            clock_time = GST_CLOCK_TIME_NONE;
        }
        // <---- Clock update

        // ----> Retrieve images
        GST_TRACE("Retrieve images");
        ret = src->_zed->retrieveImage(img, view_type, sl::MEM::CPU);
        if (ret == sl::ERROR_CODE::SUCCESS) {
            break;
        }
        if (!gst_zed_is_restarting(ret)) {
            GST_ELEMENT_ERROR(src, RESOURCE, FAILED,
                              ("Grabbing failed with error: '%s' - %s", sl::toString(ret).c_str(),
                               sl::toVerbose(ret).c_str()),
                              (NULL));
            return GST_FLOW_ERROR;
        }
        // The camera started to restart after grab(): wait for it as grab() does
        // <---- Retrieve images
    }

    // Memory mapping
    GST_TRACE("Memory mapping");
    if (FALSE == gst_buffer_map(buf, &minfo, GST_MAP_WRITE)) {
        GST_ELEMENT_ERROR(src, RESOURCE, FAILED, ("Failed to map buffer for writing"), (NULL));
        return GST_FLOW_ERROR;
    }

    // Memory copy
    GST_TRACE("Memory copy");
    sl::uchar4 *imgPtr = img.getPtr<sl::uchar4>();
    if (!imgPtr) {
        GST_ELEMENT_ERROR(src, RESOURCE, FAILED, ("img.getPtr() returned NULL — cannot memcpy"),
                          (NULL));
        gst_buffer_unmap(buf, &minfo);
        return GST_FLOW_ERROR;
    }
    memcpy(minfo.data, imgPtr, minfo.size);

    // ----> Info metadata
    GST_TRACE("Info metadata");
    sl::CameraOneInformation cam_info = src->_zed->getCameraInformation();
    ZedInfo info;
    info.cam_model = (gint) cam_info.camera_model;
    info.stream_type = src->_resolvedStreamType;   // Use resolved type for metadata
    info.grab_single_frame_width = cam_info.camera_configuration.resolution.width;
    info.grab_single_frame_height = cam_info.camera_configuration.resolution.height;
    // <---- Info metadata

    // ----> Sensors metadata
    GST_TRACE("Sensors metadata");
    ZedSensors sens;

    sens.sens_avail = TRUE;
    sl::SensorsData sens_data;
    src->_zed->getSensorsData(sens_data, sl::TIME_REFERENCE::IMAGE);

    // IMU
    GST_TRACE("IMU");
    sens.imu.imu_avail = TRUE;
#if GST_ZEDXONESRC_SDK_AT_LEAST(5, 6)
    // With imu-sampling-rate=OFF, the camera is opened without its IMU
    if (src->_imuSamplingRate == GST_ZEDXONESRC_IMU_RATE_OFF &&
        !cam_info.sensors_configuration.isSensorAvailable(sl::SENSOR_TYPE::GYROSCOPE)) {
        sens.imu.imu_avail = FALSE;
    }
#endif
    sens.imu.acc[0] = sens_data.imu.linear_acceleration.x;
    sens.imu.acc[1] = sens_data.imu.linear_acceleration.y;
    sens.imu.acc[2] = sens_data.imu.linear_acceleration.z;
    sens.imu.gyro[0] = sens_data.imu.angular_velocity.x;
    sens.imu.gyro[1] = sens_data.imu.angular_velocity.y;
    sens.imu.gyro[2] = sens_data.imu.angular_velocity.z;

    // TEMPERATURE
    GST_TRACE("TEMPERATURE");
    sens.temp.temp_avail = sens.imu.imu_avail;   // The temperature of the IMU
    float temp;
    sens_data.temperature.get(sl::SensorsData::TemperatureData::SENSOR_LOCATION::IMU, temp);
    sens.temp.temp_cam_left = temp;
    sens.temp.temp_cam_right = temp;

    sens.mag.mag_avail = FALSE;
    sens.env.env_avail = FALSE;
    // <---- Sensors metadata metadata

    // ----> Positional Tracking metadata
    GST_TRACE("Positional Tracking metadata");
    ZedPose pose;
    pose.pose_avail = FALSE;
    pose.pos_tracking_state = static_cast<int>(sl::POSITIONAL_TRACKING_STATE::OFF);
    pose.pos[0] = 0.0;
    pose.pos[1] = 0.0;
    pose.pos[2] = 0.0;
    pose.orient[0] = 0.0;
    pose.orient[1] = 0.0;
    pose.orient[2] = 0.0;
    // <---- Positional Tracking metadata

    // ----> Timestamp meta-data
    GST_TRACE("Timestamp meta-data");
    if (GST_CLOCK_TIME_IS_VALID(clock_time)) {
        GST_BUFFER_TIMESTAMP(buf) =
            GST_CLOCK_DIFF(gst_element_get_base_time(GST_ELEMENT(src)), clock_time);
        GST_BUFFER_DTS(buf) = GST_BUFFER_TIMESTAMP(buf);
    } else {
        GST_WARNING_OBJECT(src, "No pipeline clock available, buffer will have no timestamp");
        GST_BUFFER_TIMESTAMP(buf) = GST_CLOCK_TIME_NONE;
        GST_BUFFER_DTS(buf) = GST_CLOCK_TIME_NONE;
    }
    GST_BUFFER_OFFSET(buf) = src->_bufferIndex++;
    // <---- Timestamp meta-data

    GST_TRACE("PUSH Buffer meta-data");
    guint64 offset = GST_BUFFER_OFFSET(buf);
    GstZedSrcMeta *meta =
        gst_buffer_add_zed_src_meta(buf, info, pose, sens, false, 0, NULL, offset);
    gst_zedxonesrc_set_meta_timestamps(src, meta, cam_info.camera_model);

    // Buffer release
    GST_TRACE("Buffer release");
    gst_buffer_unmap(buf, &minfo);
    // gst_buffer_unref(buf); // NOTE(Walter) do not uncomment to not crash

    if (gst_zed_wait_is_unlocked(&src->_wait, unlock_count)) {
        return GST_FLOW_FLUSHING;
    }

    return GST_FLOW_OK;
}

static gboolean plugin_init(GstPlugin *plugin) {
    GST_DEBUG_CATEGORY_INIT(gst_zedxonesrc_debug, "zedxonesrc", 0,
                            "debug category for zedxonesrc element");
    gst_element_register(plugin, "zedxonesrc", GST_RANK_NONE, gst_zedxonesrc_get_type());

    return TRUE;
}

GST_PLUGIN_DEFINE(GST_VERSION_MAJOR, GST_VERSION_MINOR, zedxonesrc, "Zed X One camera source",
                  plugin_init, GST_PACKAGE_VERSION, GST_PACKAGE_LICENSE, GST_PACKAGE_NAME,
                  GST_PACKAGE_ORIGIN)
