// /////////////////////////////////////////////////////////////////////////

//
// Copyright (c) 2026, STEREOLABS.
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

// The color-correction-matrix property of the ZED sources (ZED SDK 5.6 and newer)

#pragma once

#include <cmath>
#include <gst/base/gstbasesrc.h>
#include <gst/gst.h>
#include <sl/Camera.hpp>

#define GST_ZED_CCM_SIZE 9

// Parses the color-correction-matrix property: blank text selects the color correction of the
// camera, otherwise it is the 3x3 matrix, row by row, as 9 numbers separated by spaces, commas or
// semicolons (brackets are ignored). Returns FALSE when the text is neither.
static inline gboolean gst_zed_parse_color_correction_matrix(const gchar *text,
                                                             gboolean *use_camera_ccm,
                                                             float coefficients[GST_ZED_CCM_SIZE]) {
    if (text) {
        while (g_ascii_isspace(*text)) {
            ++text;
        }
    }
    if (!text || *text == '\0') {
        *use_camera_ccm = TRUE;
        return TRUE;
    }

    gchar **tokens = g_strsplit_set(text, " \t\r\n,;[](){}<>", -1);
    guint count = 0;
    gboolean ok = TRUE;
    for (gchar **token = tokens; *token && ok; ++token) {
        if (**token == '\0') {
            continue;
        }
        if (count == GST_ZED_CCM_SIZE) {
            ok = FALSE;
            break;
        }
        gchar *end = NULL;
        const gdouble value = g_ascii_strtod(*token, &end);
        if (end == *token || *end != '\0' || !std::isfinite(static_cast<float>(value))) {
            ok = FALSE;
            break;
        }
        coefficients[count++] = static_cast<float>(value);
    }
    g_strfreev(tokens);

    if (!ok || count != GST_ZED_CCM_SIZE) {
        return FALSE;
    }
    *use_camera_ccm = FALSE;
    return TRUE;
}

static inline void gst_zed_warn_invalid_color_correction_matrix(GstElement *element,
                                                                const gchar *text) {
    GST_ELEMENT_WARNING(element, RESOURCE, SETTINGS,
                        ("Invalid ctrl-color-correction-matrix '%s': 9 numbers, row by row, "
                         "or an empty text are expected. The matrix is unchanged",
                         text),
                        (NULL));
}

static inline void gst_zed_store_color_correction_matrix(GstBaseSrc *source, GString *matrix,
                                                         gboolean *updated, const gchar *text) {
    gboolean use_camera_ccm;
    float coefficients[GST_ZED_CCM_SIZE];
    const gboolean valid =
        gst_zed_parse_color_correction_matrix(text, &use_camera_ccm, coefficients);

    GST_OBJECT_LOCK(source);
    // Keep an invalid initial value for start() to report. Once startup begins, reject bad updates
    // before replacing the value that the streaming thread and future starts use.
    if (!valid && (GST_BASE_SRC_IS_STARTING(source) || GST_BASE_SRC_IS_STARTED(source))) {
        GST_OBJECT_UNLOCK(source);
        gst_zed_warn_invalid_color_correction_matrix(GST_ELEMENT(source), text);
        return;
    }
    g_string_assign(matrix, text ? text : "");
    *updated = TRUE;
    GST_OBJECT_UNLOCK(source);
}

#if ZED_SDK_MAJOR_VERSION > 5 || (ZED_SDK_MAJOR_VERSION == 5 && ZED_SDK_MINOR_VERSION >= 6)
// Applies the matrix, or brings back the color correction of the camera. Cam is sl::Camera or
// sl::CameraOne.
template <typename Cam>
static inline sl::ERROR_CODE
gst_zed_set_color_correction_matrix(Cam &zed, gboolean use_camera_ccm,
                                    const float coefficients[GST_ZED_CCM_SIZE]) {
    if (use_camera_ccm) {
        return zed.setCameraSettings(sl::VIDEO_SETTINGS::COLOR_CORRECTION_MATRIX);
    }
    float data[GST_ZED_CCM_SIZE];
    for (int i = 0; i < GST_ZED_CCM_SIZE; ++i) {
        data[i] = coefficients[i];
    }
    return zed.setCameraSettings(sl::VIDEO_SETTINGS::COLOR_CORRECTION_MATRIX, sl::Matrix3f(data));
}
#endif
