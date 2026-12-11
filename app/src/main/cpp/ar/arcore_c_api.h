// ARCore C API (SDK 1.45) minimal ABI-mos deklaratsiyalar (rasmiy qiymatlar bilan).
#ifndef TERRA_ARCORE_C_API_H
#define TERRA_ARCORE_C_API_H
#include <stdint.h>
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef struct ArSession_ ArSession;
typedef struct ArConfig_ ArConfig;
typedef struct ArFrame_ ArFrame;
typedef struct ArCamera_ ArCamera;
typedef struct ArPose_ ArPose;
typedef struct ArAnchor_ ArAnchor;
typedef struct ArTrackable_ ArTrackable;
typedef struct ArHitResult_ ArHitResult;
typedef struct ArHitResultList_ ArHitResultList;
typedef struct ArLightEstimate_ ArLightEstimate;
typedef struct ArImage_ ArImage;
#define TERRA_AR_ENUM(name) enum name : int32_t
TERRA_AR_ENUM(ArStatus) {
    AR_SUCCESS = 0, AR_ERROR_INVALID_ARGUMENT = -1, AR_ERROR_FATAL = -2,
    AR_ERROR_SESSION_PAUSED = -3, AR_ERROR_SESSION_NOT_PAUSED = -4, AR_ERROR_NOT_TRACKING = -5,
    AR_ERROR_TEXTURE_NOT_SET = -6, AR_ERROR_MISSING_GL_CONTEXT = -7, AR_ERROR_UNSUPPORTED_CONFIGURATION = -8,
    AR_ERROR_CAMERA_PERMISSION_NOT_GRANTED = -9, AR_ERROR_DEADLINE_EXCEEDED = -10,
    AR_ERROR_RESOURCE_EXHAUSTED = -11, AR_ERROR_NOT_YET_AVAILABLE = -12, AR_ERROR_CAMERA_NOT_AVAILABLE = -13,
    AR_ERROR_ILLEGAL_STATE = -20, AR_ERROR_SESSION_UNSUPPORTED = -25,
    AR_UNAVAILABLE_ARCORE_NOT_INSTALLED = -100, AR_UNAVAILABLE_DEVICE_NOT_COMPATIBLE = -101,
    AR_UNAVAILABLE_APK_TOO_OLD = -103, AR_UNAVAILABLE_SDK_TOO_OLD = -104,
    AR_UNAVAILABLE_USER_DECLINED_INSTALLATION = -105,
};
TERRA_AR_ENUM(ArTrackingState) { AR_TRACKING_STATE_TRACKING = 0, AR_TRACKING_STATE_PAUSED = 1, AR_TRACKING_STATE_STOPPED = 2 };
TERRA_AR_ENUM(ArTrackingFailureReason) {
    AR_TRACKING_FAILURE_REASON_NONE = 0, AR_TRACKING_FAILURE_REASON_BAD_STATE = 1,
    AR_TRACKING_FAILURE_REASON_INSUFFICIENT_LIGHT = 2, AR_TRACKING_FAILURE_REASON_EXCESSIVE_MOTION = 3,
    AR_TRACKING_FAILURE_REASON_INSUFFICIENT_FEATURES = 4, AR_TRACKING_FAILURE_REASON_CAMERA_UNAVAILABLE = 5,
};
TERRA_AR_ENUM(ArDepthMode) { AR_DEPTH_MODE_DISABLED = 0, AR_DEPTH_MODE_AUTOMATIC = 1, AR_DEPTH_MODE_RAW_DEPTH_ONLY = 3 };
TERRA_AR_ENUM(ArLightEstimationMode) { AR_LIGHT_ESTIMATION_MODE_DISABLED = 0, AR_LIGHT_ESTIMATION_MODE_AMBIENT_INTENSITY = 1, AR_LIGHT_ESTIMATION_MODE_ENVIRONMENTAL_HDR = 2 };
TERRA_AR_ENUM(ArLightEstimateState) { AR_LIGHT_ESTIMATE_STATE_NOT_VALID = 0, AR_LIGHT_ESTIMATE_STATE_VALID = 1 };
TERRA_AR_ENUM(ArPlaneFindingMode) { AR_PLANE_FINDING_MODE_DISABLED = 0, AR_PLANE_FINDING_MODE_HORIZONTAL = 1, AR_PLANE_FINDING_MODE_VERTICAL = 2, AR_PLANE_FINDING_MODE_HORIZONTAL_AND_VERTICAL = 3 };
TERRA_AR_ENUM(ArUpdateMode) { AR_UPDATE_MODE_BLOCKING = 0, AR_UPDATE_MODE_LATEST_CAMERA_IMAGE = 1 };
TERRA_AR_ENUM(ArFocusMode) { AR_FOCUS_MODE_FIXED = 0, AR_FOCUS_MODE_AUTO = 1 };
TERRA_AR_ENUM(ArCoordinates2dType) {
    AR_COORDINATES_2D_TEXTURE_NORMALIZED = 1, AR_COORDINATES_2D_IMAGE_PIXELS = 2,
    AR_COORDINATES_2D_IMAGE_NORMALIZED = 3, AR_COORDINATES_2D_TEXTURE_PIXELS = 4,
    AR_COORDINATES_2D_OPENGL_NORMALIZED_DEVICE_COORDINATES = 6,
    AR_COORDINATES_2D_VIEW = 7, AR_COORDINATES_2D_VIEW_NORMALIZED = 8,
};
TERRA_AR_ENUM(ArTrackableType) {
    AR_TRACKABLE_NOT_VALID = 0, AR_TRACKABLE_BASE_TRACKABLE = 0x41520100,
    AR_TRACKABLE_PLANE = 0x41520101, AR_TRACKABLE_POINT = 0x41520102,
    AR_TRACKABLE_DEPTH_POINT = 0x41520111, AR_TRACKABLE_INSTANT_PLACEMENT_POINT = 0x41520112,
};
ArStatus ArSession_create(void* env, void* application_context, ArSession** out_session);
void ArSession_destroy(ArSession* session);
ArStatus ArSession_pause(ArSession* session);
ArStatus ArSession_resume(ArSession* session);
ArStatus ArSession_configure(ArSession* session, const ArConfig* config);
ArStatus ArSession_update(ArSession* session, ArFrame* frame);
void ArSession_setDisplayGeometry(ArSession* session, int32_t rotation, int32_t width, int32_t height);
void ArSession_setCameraTextureName(ArSession* session, uint32_t texture_id);
void ArSession_isDepthModeSupported(const ArSession* session, ArDepthMode mode, int32_t* out_supported);
void ArConfig_create(const ArSession* session, ArConfig** out_config);
void ArConfig_destroy(ArConfig* config);
void ArConfig_setDepthMode(const ArSession* session, ArConfig* config, ArDepthMode mode);
void ArConfig_setLightEstimationMode(const ArSession* session, ArConfig* config, ArLightEstimationMode mode);
void ArConfig_setPlaneFindingMode(const ArSession* session, ArConfig* config, ArPlaneFindingMode mode);
void ArConfig_setUpdateMode(const ArSession* session, ArConfig* config, ArUpdateMode mode);
void ArConfig_setFocusMode(const ArSession* session, ArConfig* config, ArFocusMode mode);
void ArFrame_create(const ArSession* session, ArFrame** out_frame);
void ArFrame_destroy(ArFrame* frame);
void ArFrame_getTimestamp(const ArSession* session, const ArFrame* frame, int64_t* out_timestamp_ns);
void ArFrame_acquireCamera(const ArSession* session, const ArFrame* frame, ArCamera** out_camera);
void ArFrame_getLightEstimate(const ArSession* session, const ArFrame* frame, ArLightEstimate* out_estimate);
void ArFrame_getAndroidSensorPose(const ArSession* session, const ArFrame* frame, ArPose* out_pose);
void ArFrame_hitTest(const ArSession* session, const ArFrame* frame, float pixel_x, float pixel_y, ArHitResultList* list);
void ArFrame_transformCoordinates2d(const ArSession* session, const ArFrame* frame,
    ArCoordinates2dType input_coordinates, int32_t number_of_vertices, const float* vertices_2d,
    ArCoordinates2dType output_coordinates, float* out_vertices_2d);
ArStatus ArFrame_acquireDepthImage16Bits(const ArSession* session, const ArFrame* frame, ArImage** out_image);
ArStatus ArFrame_acquireRawDepthConfidenceImage(const ArSession* session, const ArFrame* frame, ArImage** out_image);
void ArCamera_release(ArCamera* camera);
void ArCamera_getTrackingState(const ArSession* session, const ArCamera* camera, ArTrackingState* out_state);
void ArCamera_getTrackingFailureReason(const ArSession* session, const ArCamera* camera, ArTrackingFailureReason* out_reason);
void ArCamera_getViewMatrix(const ArSession* session, const ArCamera* camera, float* dest_col_major_4x4);
void ArCamera_getProjectionMatrix(const ArSession* session, const ArCamera* camera, float near, float far, float* dest_col_major_4x4);
void ArCamera_getPose(const ArSession* session, const ArCamera* camera, ArPose* out_pose);
void ArPose_create(const ArSession* session, const float* raw_pose_7, ArPose** out_pose);
void ArPose_destroy(ArPose* pose);
void ArPose_getMatrix(const ArSession* session, const ArPose* pose, float* out_col_major_4x4);
void ArAnchor_release(ArAnchor* anchor);
void ArAnchor_detach(ArSession* session, ArAnchor* anchor);
void ArAnchor_getPose(const ArSession* session, const ArAnchor* anchor, ArPose* out_pose);
void ArAnchor_getTrackingState(const ArSession* session, const ArAnchor* anchor, ArTrackingState* out_state);
void ArTrackable_release(ArTrackable* trackable);
void ArTrackable_getType(const ArSession* session, const ArTrackable* trackable, ArTrackableType* out_type);
void ArHitResultList_create(const ArSession* session, ArHitResultList** out_list);
void ArHitResultList_destroy(ArHitResultList* list);
void ArHitResultList_getSize(const ArSession* session, const ArHitResultList* list, int32_t* out_size);
void ArHitResultList_getItem(const ArSession* session, const ArHitResultList* list, int32_t index, ArHitResult* out_item);
void ArHitResult_create(const ArSession* session, ArHitResult** out_hit);
void ArHitResult_destroy(ArHitResult* hit);
void ArHitResult_acquireTrackable(const ArSession* session, const ArHitResult* hit, ArTrackable** out_trackable);
ArStatus ArHitResult_acquireNewAnchor(ArSession* session, ArHitResult* hit, ArAnchor** out_anchor);
void ArLightEstimate_create(const ArSession* session, ArLightEstimate** out_estimate);
void ArLightEstimate_destroy(ArLightEstimate* estimate);
void ArLightEstimate_getState(const ArSession* session, const ArLightEstimate* estimate, ArLightEstimateState* out_state);
void ArLightEstimate_getPixelIntensity(const ArSession* session, const ArLightEstimate* estimate, float* out_intensity);
void ArLightEstimate_getEnvironmentalHdrAmbientSphericalHarmonics(const ArSession* session, const ArLightEstimate* estimate, float* out_coefficients_27);
void ArLightEstimate_getEnvironmentalHdrMainLightDirection(const ArSession* session, const ArLightEstimate* estimate, float* out_direction_3);
void ArLightEstimate_getEnvironmentalHdrMainLightIntensity(const ArSession* session, const ArLightEstimate* estimate, float* out_intensity_3);
void ArImage_release(ArImage* image);
void ArImage_getWidth(const ArSession* session, const ArImage* image, int32_t* out_width);
void ArImage_getHeight(const ArSession* session, const ArImage* image, int32_t* out_height);
void ArImage_getPlaneRowStride(const ArSession* session, const ArImage* image, int32_t plane_index, int32_t* out_stride);
void ArImage_getPlaneData(const ArSession* session, const ArImage* image, int32_t plane_index, const uint8_t** out_data, int32_t* out_length);
#ifdef __cplusplus
}
#endif
#endif
