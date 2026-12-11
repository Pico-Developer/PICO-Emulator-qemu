#include "android/skin/qt/handtracking/HandDataProcessor.h"

#include <algorithm>
#include <array>
#include <cmath>

#include "aemu/base/StringFormat.h"
#include "HandAlgParms.h"
#include "android/skin/qt/handtracking/HandDiagnosticsConfig.h"
#include "android/skin/qt/handtracking/HandDiagnosticsLogger.h"
#include "android/skin/qt/handtracking/HandRuntimeConfig.h"
#include "android/skin/qt/handtracking/HandAlgWire.h"
#include "base/logging.h"

#include <QMatrix4x4>
#include <QQuaternion>

#define DEBUG 0
#if DEBUG
#define logI(fmt, ...) LOG(WARNING) << android::base::StringFormat(fmt, ##__VA_ARGS__)
#else
#define logI(fmt, ...) ((void)0)
#endif


static constexpr float kPinchOnThreshold = 0.92f;
static constexpr float kPinchOffThreshold = 0.9f;
static constexpr float kVectorEpsilon = 1e-6f;
static constexpr float kMinBoneLength = 1e-3f;

// Calculate the norm of a 3D vector
static float norm3(const std::array<float, 3>& v) {
    return std::sqrt(v[0]*v[0] + v[1]*v[1] + v[2]*v[2]);
}

// Calculate the dot product of 3D vectors
static float dot3(const std::array<float, 3>& a, const std::array<float, 3>& b) {
    return a[0]*b[0] + a[1]*b[1] + a[2]*b[2];
}

// Calculate the normalization of a 3D vector
static std::array<float, 3> normalize(const std::array<float, 3>& v) {
    float n = norm3(v);
    if (n > kVectorEpsilon) {
        return {v[0]/n, v[1]/n, v[2]/n};
    }
    return {0.0f, 0.0f, 1.0f};
}

static std::array<float, 4> normalize_quat(const std::array<float, 4>& q) {
    float n = std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
    if (n > kVectorEpsilon) {
        return {q[0] / n, q[1] / n, q[2] / n, q[3] / n};
    }
    return {0.0f, 0.0f, 0.0f, 1.0f};
}

// Calculate the cross product of 3D vectors
static std::array<float, 3> cross(const std::array<float, 3>& a, const std::array<float, 3>& b) {
    return {a[1]*b[2]-a[2]*b[1], a[2]*b[0]-a[0]*b[2], a[0]*b[1]-a[1]*b[0]};
}

// Calculate quaternion multiplication
static std::array<float,4> quatMul(const std::array<float,4>& a, const std::array<float,4>& b) {
    return {
        a[3]*b[0] + a[0]*b[3] + a[1]*b[2] - a[2]*b[1],
        a[3]*b[1] - a[0]*b[2] + a[1]*b[3] + a[2]*b[0],
        a[3]*b[2] + a[0]*b[1] - a[1]*b[0] + a[2]*b[3],
        a[3]*b[3] - a[0]*b[0] - a[1]*b[1] - a[2]*b[2]
    };
}


static std::array<float,4> quatConj(const std::array<float,4>& q){
    return {-q[0],-q[1],-q[2],q[3]};
}

static float quatDot(const std::array<float, 4>& a, const std::array<float, 4>& b) {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3];
}

static void make_quaternion_continuous(std::array<float, 4>& q,
                                       std::array<float, 4>& prev,
                                       bool& initialized) {
    if (initialized && quatDot(q, prev) < 0.0f) {
        q = {-q[0], -q[1], -q[2], -q[3]};
    }
    prev = q;
    initialized = true;
}

static std::array<float, 3> joint_position(
        const std::array<HandJointsLocation, Hand_MaxBones>& joints,
        int joint) {
    return {
        joints[joint].pose.Position.x,
        joints[joint].pose.Position.y,
        joints[joint].pose.Position.z
    };
}

static bool is_joint_valid(const std::array<HandJointsLocation, Hand_MaxBones>& joints,
                           int joint) {
    return joint >= 0 && joint < Hand_MaxBones && joints[joint].locationFlags;
}

static std::array<float, 3> subtract3(const std::array<float, 3>& a,
                                      const std::array<float, 3>& b) {
    return {a[0] - b[0], a[1] - b[1], a[2] - b[2]};
}

static constexpr int kNoJoint = -1;

static constexpr std::array<int, Hand_MaxBones> kParentJoint = {
    (int)XrHandJointEXT::XR_HAND_JOINT_WRIST_EXT,               // PALM
    kNoJoint,                                                   // WRIST
    (int)XrHandJointEXT::XR_HAND_JOINT_PALM_EXT,                // THUMB_METACARPAL
    (int)XrHandJointEXT::XR_HAND_JOINT_THUMB_METACARPAL_EXT,    // THUMB_PROXIMAL
    (int)XrHandJointEXT::XR_HAND_JOINT_THUMB_PROXIMAL_EXT,      // THUMB_DISTAL
    (int)XrHandJointEXT::XR_HAND_JOINT_THUMB_DISTAL_EXT,        // THUMB_TIP
    (int)XrHandJointEXT::XR_HAND_JOINT_PALM_EXT,                // INDEX_METACARPAL
    (int)XrHandJointEXT::XR_HAND_JOINT_INDEX_METACARPAL_EXT,    // INDEX_PROXIMAL
    (int)XrHandJointEXT::XR_HAND_JOINT_INDEX_PROXIMAL_EXT,      // INDEX_INTERMEDIATE
    (int)XrHandJointEXT::XR_HAND_JOINT_INDEX_INTERMEDIATE_EXT,  // INDEX_DISTAL
    (int)XrHandJointEXT::XR_HAND_JOINT_INDEX_DISTAL_EXT,        // INDEX_TIP
    (int)XrHandJointEXT::XR_HAND_JOINT_PALM_EXT,                // MIDDLE_METACARPAL
    (int)XrHandJointEXT::XR_HAND_JOINT_MIDDLE_METACARPAL_EXT,   // MIDDLE_PROXIMAL
    (int)XrHandJointEXT::XR_HAND_JOINT_MIDDLE_PROXIMAL_EXT,     // MIDDLE_INTERMEDIATE
    (int)XrHandJointEXT::XR_HAND_JOINT_MIDDLE_INTERMEDIATE_EXT, // MIDDLE_DISTAL
    (int)XrHandJointEXT::XR_HAND_JOINT_MIDDLE_DISTAL_EXT,       // MIDDLE_TIP
    (int)XrHandJointEXT::XR_HAND_JOINT_PALM_EXT,                // RING_METACARPAL
    (int)XrHandJointEXT::XR_HAND_JOINT_RING_METACARPAL_EXT,     // RING_PROXIMAL
    (int)XrHandJointEXT::XR_HAND_JOINT_RING_PROXIMAL_EXT,       // RING_INTERMEDIATE
    (int)XrHandJointEXT::XR_HAND_JOINT_RING_INTERMEDIATE_EXT,   // RING_DISTAL
    (int)XrHandJointEXT::XR_HAND_JOINT_RING_DISTAL_EXT,         // RING_TIP
    (int)XrHandJointEXT::XR_HAND_JOINT_PALM_EXT,                // LITTLE_METACARPAL
    (int)XrHandJointEXT::XR_HAND_JOINT_LITTLE_METACARPAL_EXT,   // LITTLE_PROXIMAL
    (int)XrHandJointEXT::XR_HAND_JOINT_LITTLE_PROXIMAL_EXT,     // LITTLE_INTERMEDIATE
    (int)XrHandJointEXT::XR_HAND_JOINT_LITTLE_INTERMEDIATE_EXT, // LITTLE_DISTAL
    (int)XrHandJointEXT::XR_HAND_JOINT_LITTLE_DISTAL_EXT        // LITTLE_TIP
};

static constexpr std::array<int, Hand_MaxBones> kFirstChildJoint = {
    kNoJoint,                                                   // PALM
    kNoJoint,                                                   // WRIST
    (int)XrHandJointEXT::XR_HAND_JOINT_THUMB_PROXIMAL_EXT,      // THUMB_METACARPAL
    (int)XrHandJointEXT::XR_HAND_JOINT_THUMB_DISTAL_EXT,        // THUMB_PROXIMAL
    (int)XrHandJointEXT::XR_HAND_JOINT_THUMB_TIP_EXT,           // THUMB_DISTAL
    kNoJoint,                                                   // THUMB_TIP
    (int)XrHandJointEXT::XR_HAND_JOINT_INDEX_PROXIMAL_EXT,      // INDEX_METACARPAL
    (int)XrHandJointEXT::XR_HAND_JOINT_INDEX_INTERMEDIATE_EXT,  // INDEX_PROXIMAL
    (int)XrHandJointEXT::XR_HAND_JOINT_INDEX_DISTAL_EXT,        // INDEX_INTERMEDIATE
    (int)XrHandJointEXT::XR_HAND_JOINT_INDEX_TIP_EXT,           // INDEX_DISTAL
    kNoJoint,                                                   // INDEX_TIP
    (int)XrHandJointEXT::XR_HAND_JOINT_MIDDLE_PROXIMAL_EXT,     // MIDDLE_METACARPAL
    (int)XrHandJointEXT::XR_HAND_JOINT_MIDDLE_INTERMEDIATE_EXT, // MIDDLE_PROXIMAL
    (int)XrHandJointEXT::XR_HAND_JOINT_MIDDLE_DISTAL_EXT,       // MIDDLE_INTERMEDIATE
    (int)XrHandJointEXT::XR_HAND_JOINT_MIDDLE_TIP_EXT,          // MIDDLE_DISTAL
    kNoJoint,                                                   // MIDDLE_TIP
    (int)XrHandJointEXT::XR_HAND_JOINT_RING_PROXIMAL_EXT,       // RING_METACARPAL
    (int)XrHandJointEXT::XR_HAND_JOINT_RING_INTERMEDIATE_EXT,   // RING_PROXIMAL
    (int)XrHandJointEXT::XR_HAND_JOINT_RING_DISTAL_EXT,         // RING_INTERMEDIATE
    (int)XrHandJointEXT::XR_HAND_JOINT_RING_TIP_EXT,            // RING_DISTAL
    kNoJoint,                                                   // RING_TIP
    (int)XrHandJointEXT::XR_HAND_JOINT_LITTLE_PROXIMAL_EXT,     // LITTLE_METACARPAL
    (int)XrHandJointEXT::XR_HAND_JOINT_LITTLE_INTERMEDIATE_EXT, // LITTLE_PROXIMAL
    (int)XrHandJointEXT::XR_HAND_JOINT_LITTLE_DISTAL_EXT,       // LITTLE_INTERMEDIATE
    (int)XrHandJointEXT::XR_HAND_JOINT_LITTLE_TIP_EXT,          // LITTLE_DISTAL
    kNoJoint                                                    // LITTLE_TIP
};

static int parent_joint_for(int joint) {
    if (joint < 0 || joint >= Hand_MaxBones) {
        return kNoJoint;
    }
    return kParentJoint[joint];
}

static int first_child_joint_for(int joint) {
    if (joint < 0 || joint >= Hand_MaxBones) {
        return kNoJoint;
    }
    return kFirstChildJoint[joint];
}

static bool get_palm_width(const std::array<HandJointsLocation, Hand_MaxBones>& joints,
                           SkeletonType hand_type,
                           std::array<float, 3>* out_width) {
    const int index_meta = (int)XrHandJointEXT::XR_HAND_JOINT_INDEX_METACARPAL_EXT;
    const int little_meta = (int)XrHandJointEXT::XR_HAND_JOINT_LITTLE_METACARPAL_EXT;
    if (!is_joint_valid(joints, index_meta) || !is_joint_valid(joints, little_meta)) {
        return false;
    }

    const auto index_pos = joint_position(joints, index_meta);
    const auto little_pos = joint_position(joints, little_meta);
    // Use a hand-specific palm-width direction so left/right hands share the same local-axis convention.
    *out_width = hand_type == SkeletonType::HandRight
                         ? subtract3(little_pos, index_pos)
                         : subtract3(index_pos, little_pos);
    return true;
}

static std::array<float, 3> calculate_palm_normal(
        const std::array<HandJointsLocation, Hand_MaxBones>& joints,
        SkeletonType hand_type) {
    const int wrist = (int)XrHandJointEXT::XR_HAND_JOINT_WRIST_EXT;
    const int palm = (int)XrHandJointEXT::XR_HAND_JOINT_PALM_EXT;
    std::array<float, 3> palm_width{};
    if (!get_palm_width(joints, hand_type, &palm_width) ||
        !is_joint_valid(joints, wrist) ||
        !is_joint_valid(joints, palm)) {
        return {0.0f, 0.0f, 0.0f};
    }

    const auto wrist_pos = joint_position(joints, wrist);
    const auto palm_pos = joint_position(joints, palm);
    const auto palm_forward = subtract3(palm_pos, wrist_pos);
    // Palm normal is used as the thumb-specific lateral reference.
    const auto normal = cross(palm_width, palm_forward);
    if (hand_type == SkeletonType::HandRight) {
        return normal;
    }
    return {-normal[0], -normal[1], -normal[2]};
}

static std::array<float,3> rotate_vec_quat(const std::array<float,4>& q, const std::array<float,3>& v){
    std::array<float,4> vq{v[0],v[1],v[2],0.0f};
    auto t = quatMul(q, vq);
    auto r = quatMul(t, quatConj(q));
    return {r[0], r[1], r[2]};
}

std::array<float, 3> local_to_global_coords(const std::array<float, 3>& local,
                                            const std::array<float, 3>& base,
                                            const std::array<float, 3>& right,
                                            const std::array<float, 3>& up,
                                            const std::array<float, 3>& front,
                                            float offset_x,
                                            float offset_y) {
    return {
        base[0] + offset_x*right[0] + offset_y*up[0] + local[0]*right[0] + (-local[1])*up[0] + local[2]*front[0],
        base[1] + offset_x*right[1] + offset_y*up[1] + local[0]*right[1] + (-local[1])*up[1] + local[2]*front[1],
        base[2] + offset_x*right[2] + offset_y*up[2] + local[0]*right[2] + (-local[1])*up[2] + local[2]*front[2]
    };
}

static std::array<float, 4> matrix_to_quaternion(const std::array<float, 3>& x_axis,
                                                 const std::array<float, 3>& y_axis,
                                                 const std::array<float, 3>& z_axis) {
    // The three orthonormal local axes are stored as matrix columns.
    float m00 = x_axis[0], m01 = y_axis[0], m02 = z_axis[0];
    float m10 = x_axis[1], m11 = y_axis[1], m12 = z_axis[1];
    float m20 = x_axis[2], m21 = y_axis[2], m22 = z_axis[2];
    float trace = m00 + m11 + m22;
    std::array<float, 4> q{};
    // Use the standard numerically stable matrix-to-quaternion branch selection.
    // Each branch picks the dominant term to avoid dividing by very small values.
    if (trace > 0) {
        float s = std::sqrt(trace + 1.0f) * 2.0f;
        q = {
            (m21 - m12) / s,
            (m02 - m20) / s,
            (m10 - m01) / s,
            0.25f * s
        };
    } else if (m00 > m11 && m00 > m22) {
        float s = std::sqrt(1.0f + m00 - m11 - m22) * 2.0f;
        q = {
            0.25f * s,
            (m01 + m10) / s,
            (m02 + m20) / s,
            (m21 - m12) / s
        };
    } else if (m11 > m22) {
        float s = std::sqrt(1.0f + m11 - m00 - m22) * 2.0f;
        q = {
            (m01 + m10) / s,
            0.25f * s,
            (m12 + m21) / s,
            (m02 - m20) / s
        };
    } else {
        float s = std::sqrt(1.0f + m22 - m00 - m11) * 2.0f;
        q = {
            (m02 + m20) / s,
            (m12 + m21) / s,
            0.25f * s,
            (m10 - m01) / s
        };
    }
    // Re-normalize to absorb small floating-point drift from the matrix conversion.
    return normalize_quat(q);
}

// Build the joint local Z axis from the bone chain direction.
// Wrist/palm use the wrist-palm segment; other joints prefer the joint->child
// direction and fall back to parent->joint when a child is unavailable.
static bool get_z_axis(const std::array<HandJointsLocation, Hand_MaxBones>& joints,
                       int joint,
                       std::array<float, 3>* out_axis) {
    const int wrist = (int)XrHandJointEXT::XR_HAND_JOINT_WRIST_EXT;
    const int palm = (int)XrHandJointEXT::XR_HAND_JOINT_PALM_EXT;
    if (!is_joint_valid(joints, joint)) {
        return false;
    }

    if (joint == wrist || joint == palm) {
        if (!is_joint_valid(joints, wrist) || !is_joint_valid(joints, palm)) {
            return false;
        }
        // Keep wrist and palm aligned to the wrist-palm segment instead of finger chains.
        *out_axis = subtract3(joint_position(joints, wrist), joint_position(joints, palm));
        return true;
    }

    const int child = first_child_joint_for(joint);
    if (is_joint_valid(joints, child)) {
        *out_axis = subtract3(joint_position(joints, joint), joint_position(joints, child));
        return true;
    }

    const int parent = parent_joint_for(joint);
    if (is_joint_valid(joints, parent)) {
        *out_axis = subtract3(joint_position(joints, parent), joint_position(joints, joint));
        return true;
    }

    return false;
}

// Provide a lateral hint for constructing the joint local X axis.
// Thumb joints prefer the palm normal to stabilize roll; other joints use palm
// width, with a fixed world-space fallback when palm-derived hints are missing.
static std::array<float, 3> get_x_hint(const std::array<HandJointsLocation, Hand_MaxBones>& joints,
                                       SkeletonType hand_type,
                                       int joint) {
    const int thumb_meta = (int)XrHandJointEXT::XR_HAND_JOINT_THUMB_METACARPAL_EXT;
    const int thumb_tip = (int)XrHandJointEXT::XR_HAND_JOINT_THUMB_TIP_EXT;
    if (joint >= thumb_meta && joint <= thumb_tip) {
        // Thumb joints use the palm normal to stabilize roll around the bone axis.
        const auto palm_normal = calculate_palm_normal(joints, hand_type);
        if (norm3(palm_normal) > kVectorEpsilon) {
            return palm_normal;
        }
    }

    std::array<float, 3> palm_width{};
    if (get_palm_width(joints, hand_type, &palm_width)) {
        return palm_width;
    }

    return {1.0f, 0.0f, 0.0f};
}
static bool compute_joint_orientation(const std::array<HandJointsLocation, Hand_MaxBones>& joints,
                                      SkeletonType hand_type,
                                      int joint,
                                      std::array<float, 4>* out_q) {
    std::array<float, 3> z_axis_raw{};
    if (!get_z_axis(joints, joint, &z_axis_raw)) {
        return false;
    }

    const auto z_axis = normalize(z_axis_raw);
    const auto x_hint = get_x_hint(joints, hand_type, joint);
    const float x_hint_dot_z = dot3(x_hint, z_axis);
    // Remove the component along Z so the final X stays orthogonal to the bone direction.
    const auto x_proj = subtract3(x_hint, {
        x_hint_dot_z * z_axis[0],
        x_hint_dot_z * z_axis[1],
        x_hint_dot_z * z_axis[2]
    });
    std::array<float, 3> x_axis = normalize(x_proj);
    if (norm3(x_axis) < kVectorEpsilon) {
        // Fallback for degenerate poses where the lateral hint nearly collapses onto Z.
        x_axis = normalize(cross({0.0f, 1.0f, 0.0f}, z_axis));
    }
    const auto y_axis = cross(z_axis, x_axis);
    *out_q = matrix_to_quaternion(x_axis, y_axis, z_axis);
    return true;
}

void calculate_joint_orientations(std::array<HandJointsLocation, Hand_MaxBones>& joints, SkeletonType hand_type) {
    static std::array<float, 4> s_prev_joint_q[2][Hand_MaxBones]{};
    static bool s_joint_q_inited[2][Hand_MaxBones]{};
    int hand_idx = (hand_type == SkeletonType::HandRight) ? 1 : 0;
    static constexpr std::array<int, Hand_MaxBones> kJointOrder = {
        (int)XrHandJointEXT::XR_HAND_JOINT_PALM_EXT,
        (int)XrHandJointEXT::XR_HAND_JOINT_WRIST_EXT,
        (int)XrHandJointEXT::XR_HAND_JOINT_THUMB_METACARPAL_EXT,
        (int)XrHandJointEXT::XR_HAND_JOINT_THUMB_PROXIMAL_EXT,
        (int)XrHandJointEXT::XR_HAND_JOINT_THUMB_DISTAL_EXT,
        (int)XrHandJointEXT::XR_HAND_JOINT_THUMB_TIP_EXT,
        (int)XrHandJointEXT::XR_HAND_JOINT_INDEX_METACARPAL_EXT,
        (int)XrHandJointEXT::XR_HAND_JOINT_INDEX_PROXIMAL_EXT,
        (int)XrHandJointEXT::XR_HAND_JOINT_INDEX_INTERMEDIATE_EXT,
        (int)XrHandJointEXT::XR_HAND_JOINT_INDEX_DISTAL_EXT,
        (int)XrHandJointEXT::XR_HAND_JOINT_INDEX_TIP_EXT,
        (int)XrHandJointEXT::XR_HAND_JOINT_MIDDLE_METACARPAL_EXT,
        (int)XrHandJointEXT::XR_HAND_JOINT_MIDDLE_PROXIMAL_EXT,
        (int)XrHandJointEXT::XR_HAND_JOINT_MIDDLE_INTERMEDIATE_EXT,
        (int)XrHandJointEXT::XR_HAND_JOINT_MIDDLE_DISTAL_EXT,
        (int)XrHandJointEXT::XR_HAND_JOINT_MIDDLE_TIP_EXT,
        (int)XrHandJointEXT::XR_HAND_JOINT_RING_METACARPAL_EXT,
        (int)XrHandJointEXT::XR_HAND_JOINT_RING_PROXIMAL_EXT,
        (int)XrHandJointEXT::XR_HAND_JOINT_RING_INTERMEDIATE_EXT,
        (int)XrHandJointEXT::XR_HAND_JOINT_RING_DISTAL_EXT,
        (int)XrHandJointEXT::XR_HAND_JOINT_RING_TIP_EXT,
        (int)XrHandJointEXT::XR_HAND_JOINT_LITTLE_METACARPAL_EXT,
        (int)XrHandJointEXT::XR_HAND_JOINT_LITTLE_PROXIMAL_EXT,
        (int)XrHandJointEXT::XR_HAND_JOINT_LITTLE_INTERMEDIATE_EXT,
        (int)XrHandJointEXT::XR_HAND_JOINT_LITTLE_DISTAL_EXT,
        (int)XrHandJointEXT::XR_HAND_JOINT_LITTLE_TIP_EXT
    };

    for (int joint : kJointOrder) {
        std::array<float, 4> q{};
        if (!compute_joint_orientation(joints, hand_type, joint, &q)) {
            continue;
        }
        make_quaternion_continuous(q,
                                   s_prev_joint_q[hand_idx][joint],
                                   s_joint_q_inited[hand_idx][joint]);
        joints[joint].pose.Orientation = {q[0], q[1], q[2], q[3]};
    }
}

void calculate_joint_positions(std::array<HandJointsLocation, Hand_MaxBones>& joints,
                               const std::vector<std::array<float, 3>>& world_landmarks,
                               const std::array<float, 3>& base,
                               const std::array<float, 3>& right,
                               const std::array<float, 3>& up,
                               const std::array<float, 3>& front,
                               float offset_x,
                               float offset_y) {
    // Write position and mark validity (0xF means position available)
    auto set_pos = [&](int idx, const std::array<float, 3>& p) {
        joints[idx].pose.Position = {p[0], p[1], p[2]};
        joints[idx].locationFlags = 0x0000000F;
    };
    // Direct mapping 21->26: MediaPipe 21 points mapped to OpenXR joint indices (metacarpals and wrist root to be completed later)
    const int map_dst[MediaPipe_Joints_Num] = {
        (int)XrHandJointEXT::XR_HAND_JOINT_WRIST_EXT,
        (int)XrHandJointEXT::XR_HAND_JOINT_THUMB_METACARPAL_EXT,
        (int)XrHandJointEXT::XR_HAND_JOINT_THUMB_PROXIMAL_EXT,
        (int)XrHandJointEXT::XR_HAND_JOINT_THUMB_DISTAL_EXT,
        (int)XrHandJointEXT::XR_HAND_JOINT_THUMB_TIP_EXT,
        (int)XrHandJointEXT::XR_HAND_JOINT_INDEX_PROXIMAL_EXT,
        (int)XrHandJointEXT::XR_HAND_JOINT_INDEX_INTERMEDIATE_EXT,
        (int)XrHandJointEXT::XR_HAND_JOINT_INDEX_DISTAL_EXT,
        (int)XrHandJointEXT::XR_HAND_JOINT_INDEX_TIP_EXT,
        (int)XrHandJointEXT::XR_HAND_JOINT_MIDDLE_PROXIMAL_EXT,
        (int)XrHandJointEXT::XR_HAND_JOINT_MIDDLE_INTERMEDIATE_EXT,
        (int)XrHandJointEXT::XR_HAND_JOINT_MIDDLE_DISTAL_EXT,
        (int)XrHandJointEXT::XR_HAND_JOINT_MIDDLE_TIP_EXT,
        (int)XrHandJointEXT::XR_HAND_JOINT_RING_PROXIMAL_EXT,
        (int)XrHandJointEXT::XR_HAND_JOINT_RING_INTERMEDIATE_EXT,
        (int)XrHandJointEXT::XR_HAND_JOINT_RING_DISTAL_EXT,
        (int)XrHandJointEXT::XR_HAND_JOINT_RING_TIP_EXT,
        (int)XrHandJointEXT::XR_HAND_JOINT_LITTLE_PROXIMAL_EXT,
        (int)XrHandJointEXT::XR_HAND_JOINT_LITTLE_INTERMEDIATE_EXT,
        (int)XrHandJointEXT::XR_HAND_JOINT_LITTLE_DISTAL_EXT,
        (int)XrHandJointEXT::XR_HAND_JOINT_LITTLE_TIP_EXT
    };
    for (int i = 0; i < MediaPipe_Joints_Num; ++i) {
        auto gp = local_to_global_coords(world_landmarks[i], base, right, up, front, offset_x, offset_y);
        set_pos(map_dst[i], gp);
    }
    auto j1 = joints[(int)XrHandJointEXT::XR_HAND_JOINT_WRIST_EXT];
    auto j2 = joints[(int)XrHandJointEXT::XR_HAND_JOINT_THUMB_METACARPAL_EXT];
    auto j4 = joints[(int)XrHandJointEXT::XR_HAND_JOINT_THUMB_DISTAL_EXT];
    auto j12 = joints[(int)XrHandJointEXT::XR_HAND_JOINT_MIDDLE_PROXIMAL_EXT];
    // Estimate metacarpal ratio k: use "wrist->thumb metacarpal length / wrist->thumb distal total length", clamped to [0.2, 0.5]
    float k = 0.35f;
    if (j1.locationFlags && j2.locationFlags && j4.locationFlags) {
        std::array<float,3> v12{j2.pose.Position.x-j1.pose.Position.x, j2.pose.Position.y-j1.pose.Position.y, j2.pose.Position.z-j1.pose.Position.z};
        std::array<float,3> v14{j4.pose.Position.x-j1.pose.Position.x, j4.pose.Position.y-j1.pose.Position.y, j4.pose.Position.z-j1.pose.Position.z};
        float len12 = norm3(v12);
        float len14 = norm3(v14);
        if (len14 > kMinBoneLength) {
            k = std::fmax(0.2f, std::fmin(0.5f, len12/len14));
        }
    }
    // Complete four-finger metacarpal positions along "wrist->proximal" direction using ratio k
    struct Pair { int prox; int meta; };
    Pair pairs[4] = {
        {(int)XrHandJointEXT::XR_HAND_JOINT_INDEX_PROXIMAL_EXT, (int)XrHandJointEXT::XR_HAND_JOINT_INDEX_METACARPAL_EXT},
        {(int)XrHandJointEXT::XR_HAND_JOINT_MIDDLE_PROXIMAL_EXT, (int)XrHandJointEXT::XR_HAND_JOINT_MIDDLE_METACARPAL_EXT},
        {(int)XrHandJointEXT::XR_HAND_JOINT_RING_PROXIMAL_EXT, (int)XrHandJointEXT::XR_HAND_JOINT_RING_METACARPAL_EXT},
        {(int)XrHandJointEXT::XR_HAND_JOINT_LITTLE_PROXIMAL_EXT, (int)XrHandJointEXT::XR_HAND_JOINT_LITTLE_METACARPAL_EXT}
    };
    for (auto& p : pairs) {
        auto prox = joints[p.prox];
        if (j1.locationFlags && prox.locationFlags) {
            std::array<float,3> vec{prox.pose.Position.x-j1.pose.Position.x, prox.pose.Position.y-j1.pose.Position.y, prox.pose.Position.z-j1.pose.Position.z};
            std::array<float,3> pos{j1.pose.Position.x+k*vec[0], j1.pose.Position.y+k*vec[1], j1.pose.Position.z+k*vec[2]};
            set_pos(p.meta, pos);
        }
    }
    // Complete palm root (index 0): take midpoint between "middle metacarpal" and "middle proximal" as palm root
    auto j11 = joints[(int)XrHandJointEXT::XR_HAND_JOINT_MIDDLE_METACARPAL_EXT];
    if (j11.locationFlags && j12.locationFlags) {
        std::array<float,3> mid{
            (j11.pose.Position.x+j12.pose.Position.x)/2.0f,
            (j11.pose.Position.y+j12.pose.Position.y)/2.0f,
            (j11.pose.Position.z+j12.pose.Position.z)/2.0f
        };
        set_pos(0, mid);
    }
}


void calculate_joint_radius(std::array<HandJointsLocation, Hand_MaxBones>& joints) {
    auto set_radius = [&](int idx, float s){
        if (joints[idx].locationFlags) joints[idx].radius = s;
    };
#if CALCULATE_JOINT_RADIUS
    int wrist_idx = (int)XrHandJointEXT::XR_HAND_JOINT_WRIST_EXT;
    int mid_prox_idx = (int)XrHandJointEXT::XR_HAND_JOINT_MIDDLE_PROXIMAL_EXT;
    float base_size = 0.05f;
    if (joints[wrist_idx].locationFlags && joints[mid_prox_idx].locationFlags) {
        std::array<float,3> v{
            joints[mid_prox_idx].pose.Position.x - joints[wrist_idx].pose.Position.x,
            joints[mid_prox_idx].pose.Position.y - joints[wrist_idx].pose.Position.y,
            joints[mid_prox_idx].pose.Position.z - joints[wrist_idx].pose.Position.z
        };
        base_size = std::fmax(0.03f, std::fmin(0.12f, 0.5f * norm3(v)));
    }

    float r_wrist = 0.8f * base_size;
    float r_palm = 0.7f * base_size;
    float r_meta = 0.6f * base_size;
    float r_prox = 0.5f * base_size;
    float r_inter = 0.4f * base_size;
    float r_dist = 0.35f * base_size;
    float r_tip  = 0.30f * base_size;
    set_radius((int)XrHandJointEXT::XR_HAND_JOINT_WRIST_EXT, r_wrist);
    set_radius((int)XrHandJointEXT::XR_HAND_JOINT_PALM_EXT, r_palm);
    int metas[] = {
        (int)XrHandJointEXT::XR_HAND_JOINT_THUMB_METACARPAL_EXT,
        (int)XrHandJointEXT::XR_HAND_JOINT_INDEX_METACARPAL_EXT,
        (int)XrHandJointEXT::XR_HAND_JOINT_MIDDLE_METACARPAL_EXT,
        (int)XrHandJointEXT::XR_HAND_JOINT_RING_METACARPAL_EXT,
        (int)XrHandJointEXT::XR_HAND_JOINT_LITTLE_METACARPAL_EXT
    };
    for (int idx : metas) set_radius(idx, r_meta);
    int proxes[] = {
        (int)XrHandJointEXT::XR_HAND_JOINT_THUMB_PROXIMAL_EXT,
        (int)XrHandJointEXT::XR_HAND_JOINT_INDEX_PROXIMAL_EXT,
        (int)XrHandJointEXT::XR_HAND_JOINT_MIDDLE_PROXIMAL_EXT,
        (int)XrHandJointEXT::XR_HAND_JOINT_RING_PROXIMAL_EXT,
        (int)XrHandJointEXT::XR_HAND_JOINT_LITTLE_PROXIMAL_EXT
    };
    for (int idx : proxes) set_radius(idx, r_prox);
    int inters[] = {
        (int)XrHandJointEXT::XR_HAND_JOINT_INDEX_INTERMEDIATE_EXT,
        (int)XrHandJointEXT::XR_HAND_JOINT_MIDDLE_INTERMEDIATE_EXT,
        (int)XrHandJointEXT::XR_HAND_JOINT_RING_INTERMEDIATE_EXT,
        (int)XrHandJointEXT::XR_HAND_JOINT_LITTLE_INTERMEDIATE_EXT
    };
    for (int idx : inters) set_radius(idx, r_inter);
    int dists[] = {
        (int)XrHandJointEXT::XR_HAND_JOINT_THUMB_DISTAL_EXT,
        (int)XrHandJointEXT::XR_HAND_JOINT_INDEX_DISTAL_EXT,
        (int)XrHandJointEXT::XR_HAND_JOINT_MIDDLE_DISTAL_EXT,
        (int)XrHandJointEXT::XR_HAND_JOINT_RING_DISTAL_EXT,
        (int)XrHandJointEXT::XR_HAND_JOINT_LITTLE_DISTAL_EXT
    };
    for (int idx : dists) set_radius(idx, r_dist);
    int tips[] = {
        (int)XrHandJointEXT::XR_HAND_JOINT_THUMB_TIP_EXT,
        (int)XrHandJointEXT::XR_HAND_JOINT_INDEX_TIP_EXT,
        (int)XrHandJointEXT::XR_HAND_JOINT_MIDDLE_TIP_EXT,
        (int)XrHandJointEXT::XR_HAND_JOINT_RING_TIP_EXT,
        (int)XrHandJointEXT::XR_HAND_JOINT_LITTLE_TIP_EXT
    };
    for (int idx : tips) set_radius(idx, r_tip);
#else
    for (int i = 0; i < Hand_MaxBones; ++i) {
        set_radius(i, 0.015f);
    }
#endif
}

std::array<HandJointsLocation, Hand_MaxBones> complete_xr_joints(const std::vector<std::array<float, 3>>& world_landmarks,
                                                                SkeletonType hand_type,
                                                                const std::array<float,3>& base,
                                                                const std::array<float,3>& right,
                                                                const std::array<float,3>& up,
                                                                const std::array<float,3>& front,
                                                                float offset_x,
                                                                float offset_y) {
    std::array<HandJointsLocation, Hand_MaxBones> joints{};
    calculate_joint_positions(joints, world_landmarks, base, right, up, front, offset_x, offset_y);
    calculate_joint_radius(joints);
    return joints;
}

std::pair<std::array<float, 4>, int32_t> calculate_pinch_strength(
        const std::array<HandJointsLocation, Hand_MaxBones>& joints,
        int32_t prev_pinches) {
    // Output: four-finger pinch strength (0-1) and pinch state bits (bit0=index, bit1=middle, bit2=ring, bit3=pinky)
    std::array<float, 4> strengths{0.0f,0.0f,0.0f,0.0f};
    int32_t pinches = 0;
    // Take thumb tip position (index 5) as reference point for distance to other tips
    std::array<float, 3> thumb = {
        joints[(int)XrHandJointEXT::XR_HAND_JOINT_THUMB_TIP_EXT].pose.Position.x,
        joints[(int)XrHandJointEXT::XR_HAND_JOINT_THUMB_TIP_EXT].pose.Position.y,
        joints[(int)XrHandJointEXT::XR_HAND_JOINT_THUMB_TIP_EXT].pose.Position.z
    };
    // Indices of four tips: index (10), middle (15), ring (20), pinky (25)
    int tips[4] = {
        (int)XrHandJointEXT::XR_HAND_JOINT_INDEX_TIP_EXT,
        (int)XrHandJointEXT::XR_HAND_JOINT_MIDDLE_TIP_EXT,
        (int)XrHandJointEXT::XR_HAND_JOINT_RING_TIP_EXT,
        (int)XrHandJointEXT::XR_HAND_JOINT_LITTLE_TIP_EXT
    };
    // Base point for dynamic reference length: prefer wrist (1), otherwise use palm root (0)
    std::array<float, 3> wrist = joints[(int)XrHandJointEXT::XR_HAND_JOINT_WRIST_EXT].locationFlags ?
    std::array<float, 3> {
        joints[(int)XrHandJointEXT::XR_HAND_JOINT_WRIST_EXT].pose.Position.x,
        joints[(int)XrHandJointEXT::XR_HAND_JOINT_WRIST_EXT].pose.Position.y,
        joints[(int)XrHandJointEXT::XR_HAND_JOINT_WRIST_EXT].pose.Position.z
    } : std::array<float, 3> {
        joints[(int)XrHandJointEXT::XR_HAND_JOINT_PALM_EXT].pose.Position.x,
        joints[(int)XrHandJointEXT::XR_HAND_JOINT_PALM_EXT].pose.Position.y,
        joints[(int)XrHandJointEXT::XR_HAND_JOINT_PALM_EXT].pose.Position.z
    };
    // Calculate distance from each tip to wrist/palm root to estimate overall hand size
    float tip_dists[4];
    for (int i = 0; i < 4; ++i) {
        // Current tip position
        std::array<float,3> tip = {
            joints[tips[i]].pose.Position.x,
            joints[tips[i]].pose.Position.y,
            joints[tips[i]].pose.Position.z
        };
        // Vector from tip to wrist/palm root
        std::array<float,3> dw{tip[0]-wrist[0], tip[1]-wrist[1], tip[2]-wrist[2]};
        // Its length serves as the characteristic scale for that finger
        tip_dists[i] = norm3(dw);
        // logI("tip_dists[%d]: %.3f", i, tip_dists[i]);
    }
    // Hand size estimation: use twice the distance of "middle proximal -> wrist/palm root", palm is not easily bent, scale is more stable
    float hand_size = 0.0f;
    int mid_prox = (int)XrHandJointEXT::XR_HAND_JOINT_MIDDLE_PROXIMAL_EXT;
    if (joints[mid_prox].locationFlags) {
        std::array<float,3> p{joints[mid_prox].pose.Position.x, joints[mid_prox].pose.Position.y, joints[mid_prox].pose.Position.z};
        std::array<float,3> dw{p[0]-wrist[0], p[1]-wrist[1], p[2]-wrist[2]};
        hand_size = 2.0f * norm3(dw);
    } else {
        float tip_max = std::fmax(std::fmax(tip_dists[0], tip_dists[1]), std::fmax(tip_dists[2], tip_dists[3]));
        hand_size = tip_max;
    }

    logI("hand_size: %.3f", hand_size);

    for (int i = 0; i < 4; ++i) {
        // Current tip position
        std::array<float,3> tip = {
            joints[tips[i]].pose.Position.x,
            joints[tips[i]].pose.Position.y,
            joints[tips[i]].pose.Position.z};
        // Vector from thumb tip to current tip
        std::array<float,3> tip2thumb{
            thumb[0]-tip[0],
            thumb[1]-tip[1],
            thumb[2]-tip[2]};
        // Length of this vector is the actual distance between two tips
        float dist = norm3(tip2thumb);
        // Normalize distance by hand size to get pinch strength (smaller distance means higher strength, truncated to [0,1])
        float strength = 1.0f - dist/hand_size;
        strength = std::fmax(strength, 0.0f);

        logI("finger %d: distance: %.3f, strength: %.3f", i, dist, strength);
        logI("tip: %.3f, %.3f, %.3f", tip[0], tip[1], tip[2]);

        strengths[i] = strength;
        // Whether in pinch state in previous frame (used for hysteresis to reduce jitter)
        bool prev_on = ((prev_pinches >> (i+1)) & 1) != 0;
        // Enter threshold: set bit if strength reaches kPinchOnThreshold
        if (strength >= kPinchOnThreshold) {
            pinches |= (1<<(i+1));
        // Exit threshold: keep set if previously set and strength still above kPinchOffThreshold (hysteresis)
        } else if (prev_on && strength >= kPinchOffThreshold) {
            pinches |= (1<<(i+1));
        }
    }
    int32_t finger_bits = pinches & ((1<<1) | (1<<2) | (1<<3) | (1<<4));
    if (finger_bits) {
        pinches |= 1;
    } else {
        pinches &= ~1;
    }
    // Return four-finger pinch strength and pinch state bitmask
    return {strengths, pinches};
}

// Calculate kinematic velocity (per-frame difference of position/orientation)
// Input: previous frame prev, current frame curr, dt is time difference (seconds)
// Process:
// 1) Position velocity = (curr.Position - prev.Position) / dt
// 2) Orientation "angular velocity" (simplified to component difference) = (curr.Orientation - prev.Orientation) / dt
// Output: Posef for each joint, containing velocity components of Position/Orientation respectively
std::array<Pose_f, Hand_MaxBones> calculate_kinematics(const std::array<HandJointsLocation, Hand_MaxBones>& prev, const std::array<HandJointsLocation, Hand_MaxBones>& curr, float dt) {

    std::array<Pose_f,Hand_MaxBones> vels{};
    for (int i = 0; i < Hand_MaxBones; ++i) {
        Pose_f pose;
        pose.Position = {(curr[i].pose.Position.x-prev[i].pose.Position.x)/dt,
                         (curr[i].pose.Position.y-prev[i].pose.Position.y)/dt,
                         (curr[i].pose.Position.z-prev[i].pose.Position.z)/dt};
        pose.Orientation = {(curr[i].pose.Orientation.x-prev[i].pose.Orientation.x)/dt,
                            (curr[i].pose.Orientation.y-prev[i].pose.Orientation.y)/dt,
                            (curr[i].pose.Orientation.z-prev[i].pose.Orientation.z)/dt,
                            (curr[i].pose.Orientation.w-prev[i].pose.Orientation.w)/dt};
        vels[i] = pose;
    }
    return vels;
}

void map_openxr_poses(const std::array<HandJointsLocation, Hand_MaxBones>& joints, std::array<Pose_f, Hand_Pinch_Num>& pinch_poses, Pose_f& aim_pose, Pose_f& poke_pose, Pose_f& grip_pose) {
    pinch_poses[0] = joints[(int)XrHandJointEXT::XR_HAND_JOINT_INDEX_TIP_EXT].pose;
    pinch_poses[1] = joints[(int)XrHandJointEXT::XR_HAND_JOINT_MIDDLE_TIP_EXT].pose;
    pinch_poses[2] = joints[(int)XrHandJointEXT::XR_HAND_JOINT_RING_TIP_EXT].pose;
    pinch_poses[3] = joints[(int)XrHandJointEXT::XR_HAND_JOINT_LITTLE_TIP_EXT].pose;
    aim_pose = joints[(int)XrHandJointEXT::XR_HAND_JOINT_INDEX_TIP_EXT].pose;
    poke_pose = joints[(int)XrHandJointEXT::XR_HAND_JOINT_INDEX_TIP_EXT].pose;
    grip_pose = joints[(int)XrHandJointEXT::XR_HAND_JOINT_PALM_EXT].pose;
}

static float apply_pointer_sensitivity_axis(float input) {
    if (!HandRuntimeConfig::isPointerSensitivityEnabled()) {
        return input;
    }
    const float sensitivity =
            HandRuntimeConfig::getPointerSensitivityMultiplier();
    const float deadZone =
            HandRuntimeConfig::getPointerSensitivityDeadZone();
    const float curve = HandRuntimeConfig::getPointerSensitivityCurve();
    const float absInput = std::abs(input);
    if (absInput < deadZone) {
        return 0.0f;
    }
    const float sign = input > 0.0f ? 1.0f : -1.0f;
    const float normalizedInput = (absInput - deadZone) / (0.5f - deadZone);
    const float amplified =
            std::pow(normalizedInput, 1.0f / curve) * sensitivity;
    return sign * std::min(amplified, 0.5f) * 0.5f;
}

// Process one frame of raw hand data and generate Wire frame:
// Input:
// - hands_world_landmarks: 21 world coordinate points for each hand
// - handedness: left/right hand marker
// - prev_frame: previous Wire frame (for hysteresis and velocity)
// - timestamp_ms: timestamp
// - pixel_nx/pixel_ny: normalized image coordinates of wrist point (for spatial offset)
// Process:
// 1) Clamp pixel coordinates to [0,1], calculate spatial offset (offset_x/offset_y) combined with FOV and viewport
// 2) Complete 26 joints and calculate parent-to-child orientation
// 3) Calculate pinch strength and hysteresis Pinches, get OpenXR mapping and ClickStrength
// 4) Fuse gestures: high-confidence "fist" -> fistClick, otherwise pinchClick if pinching
// 5) If previous frame exists, calculate velocity for each joint and root node velocity
// Output: single hand HandStateForAlg and left/right hand marker
bool process_single_hand_result_wire(
        const std::vector<std::array<float, 3>>& world_landmark,
        const std::string& handedness,
        const HandFrameWire* prev_frame,
        int64_t timestamp_ms,
        const QVector3D& palm_center,
        HandOneEuroFilter* filter,
        HandStateForAlg* out_state,
        bool* out_is_right,
        const HandProcessorDiagnosticsContext* diagnostics) {

    if (!out_state || !out_is_right) {
        return false;
    }
    if (world_landmark.size() != MediaPipe_Joints_Num) {
        return false;
    }

    SkeletonType type =
            (handedness.size() && (handedness[0] == 'R' || handedness[0] == 'r'))
                    ? SkeletonType::HandRight
                    : SkeletonType::HandLeft;

    double hfov_deg = HandRuntimeConfig::getHFovDeg();
    int vw = HandRuntimeConfig::getViewportW();
    int vh = HandRuntimeConfig::getViewportH();
    double aspect = (vw > 0 && vh > 0) ? (double)vw / (double)vh : 16.0 / 9.0;
    double hfov_rad = hfov_deg * M_PI / 180.0;
    double vfov_rad = 2.0 * std::atan(std::tan(hfov_rad / 2.0) / aspect);
    std::array<float, 3> base;
    std::array<float, 3> right;
    std::array<float, 3> up;
    std::array<float, 3> front;
    float offset_x;
    float offset_y;

    float pcx = (float)palm_center.x() - 0.5f;
    float pcy = 0.5f - (float)palm_center.y();
    pcx = apply_pointer_sensitivity_axis(pcx);
    pcy = apply_pointer_sensitivity_axis(pcy);
    float rawPcx = pcx;
    float rawPcy = pcy;
    if (diagnostics && diagnostics->has_raw_palm_center_for_stats) {
        rawPcx = static_cast<float>(
                diagnostics->raw_palm_center_for_stats.x()) - 0.5f;
        rawPcy = 0.5f - static_cast<float>(
                diagnostics->raw_palm_center_for_stats.y());
        rawPcx = apply_pointer_sensitivity_axis(rawPcx);
        rawPcy = apply_pointer_sensitivity_axis(rawPcy);
    }
    double Zmag = type == SkeletonType::HandRight
                          ? HandRuntimeConfig::getPointerDepthRight()
                          : HandRuntimeConfig::getPointerDepthLeft();
    offset_x = (float)(pcx * 2.0 * Zmag *
                       std::tan(hfov_rad / 2.0));
    offset_y = (float)(pcy * 2.0 * Zmag *
                       std::tan(vfov_rad / 2.0));
    std::array<float, 4> q{(float)HandRuntimeConfig::getHmdRotX(),
                           (float)HandRuntimeConfig::getHmdRotY(),
                           (float)HandRuntimeConfig::getHmdRotZ(),
                           (float)HandRuntimeConfig::getHmdRotW()};
    front = rotate_vec_quat(q, {0.0f, 0.0f, -1.0f});
    right = rotate_vec_quat(q, {1.0f, 0.0f, 0.0f});
    up = rotate_vec_quat(q, {0.0f, 1.0f, 0.0f});
    base = {(float)HandRuntimeConfig::getHmdPosX() + (float)Zmag * front[0],
            (float)HandRuntimeConfig::getHmdPosY() + (float)Zmag * front[1],
            (float)HandRuntimeConfig::getHmdPosZ() + (float)Zmag * front[2]};
    auto joints = complete_xr_joints(world_landmark, type, base, right, up, front,
                                     offset_x, offset_y);
    const auto jointsBeforeOneEuro = joints;
    // OneEuroFilter smooths finger joint positions (parameters hot-adjusted from HandRuntimeConfig)
    double tSeconds = timestamp_ms / 1000.0;
    const bool xyMotionLagStatsEnabled =
            HandDiagnosticsConfig::isFilterStatsEnabled();
    const bool zMotionLagStatsEnabled =
            HandDiagnosticsConfig::isZFilterStatsEnabled();
    if (HandRuntimeConfig::isLandmarkFilterEnabled()) {
        filter->updateParams();
        filter->apply(joints, tSeconds);
    } else {
        filter->reset();
    }
    const auto* rawWorldLandmarksForStats =
            diagnostics ? diagnostics->raw_world_landmarks_for_stats : nullptr;
    if (rawWorldLandmarksForStats &&
        rawWorldLandmarksForStats->size() == MediaPipe_Joints_Num) {
        double rawZmag = Zmag;
        if (diagnostics &&
            diagnostics->has_raw_depth_meters_for_stats &&
            std::isfinite(diagnostics->raw_depth_meters_for_stats) &&
            diagnostics->raw_depth_meters_for_stats > 0.0f) {
            rawZmag = diagnostics->raw_depth_meters_for_stats;
        }
        const float rawOffsetX = static_cast<float>(
                rawPcx * 2.0 * rawZmag * std::tan(hfov_rad / 2.0));
        const float rawOffsetY = static_cast<float>(
                rawPcy * 2.0 * rawZmag * std::tan(vfov_rad / 2.0));
        const std::array<float, 3> rawBase = {
                static_cast<float>(HandRuntimeConfig::getHmdPosX() +
                                   rawZmag * front[0]),
                static_cast<float>(HandRuntimeConfig::getHmdPosY() +
                                   rawZmag * front[1]),
                static_cast<float>(HandRuntimeConfig::getHmdPosZ() +
                                   rawZmag * front[2])};
        const auto rawJointsForStats = complete_xr_joints(
                *rawWorldLandmarksForStats, type, rawBase, right, up, front,
                rawOffsetX, rawOffsetY);
        if (xyMotionLagStatsEnabled) {
            HandDiagnosticsLogger::recordSkeletonXyMotionLagStats(
                    type,
                    timestamp_ms,
                    rawJointsForStats,
                    jointsBeforeOneEuro,
                    joints);
        }
        if (zMotionLagStatsEnabled) {
            HandDiagnosticsLogger::recordSkeletonZMotionLagStats(
                    type,
                    timestamp_ms,
                    rawJointsForStats,
                    jointsBeforeOneEuro,
                    joints);
        }
    }
    // Defer orientation calculation until positions are filtered.
    calculate_joint_orientations(joints, type);
    if (DEBUG && !world_landmark.empty()) {
        auto& l = world_landmark[0];
        logI("HT_DEBUG: local_wrist=[%.3f, %.3f, %.3f] root_pos=[%.3f, %.3f, %.3f]",
             l[0], l[1], l[2], joints[0].pose.Position.x,
             joints[0].pose.Position.y, joints[0].pose.Position.z);
    }

    HandStateForAlg hand_state{};
    hand_state.Status = (int16_t)((int)HandTrackingStatus::HandTracked |
                                  (int)HandTrackingStatus::RayValid |
                                  (int)HandTrackingStatus::InputStateValid);
    hand_state.RootPose = joints[0];
    for (int j = 0; j < Hand_MaxBones; ++j) {
        hand_state.BonePose[j] = joints[j];
    }

    int32_t prev_bits = 0;
    bool is_right = (type == SkeletonType::HandRight);
    if (prev_frame &&
        ((is_right && prev_frame->has_right) ||
         (!is_right && prev_frame->has_left))) {
        const HandStateForAlg& prev =
                (type == SkeletonType::HandRight ? prev_frame->right
                                                 : prev_frame->left);
        prev_bits = prev.Pinches;
    }
    auto pinch_strengths = calculate_pinch_strength(joints, prev_bits);
    for (int k = 0; k < Hand_MaxPinch - 1; ++k) {
        hand_state.PinchStrength[k] = pinch_strengths.first[k];
    }
    hand_state.PinchStrength[Hand_MaxPinch - 1] = 0.0f;
    hand_state.Pinches = (int16_t)pinch_strengths.second;

    if (!is_right) {
        if (!HandRuntimeConfig::isLeftHandPinchEnabled()) {
            for (int k = 0; k < Hand_MaxPinch; ++k) {
                hand_state.PinchStrength[k] = 0.0f;
            }
            hand_state.Pinches = 0;
        }
    } else {
        if (!HandRuntimeConfig::isRightHandPinchEnabled()) {
            for (int k = 0; k < Hand_MaxPinch; ++k) {
                hand_state.PinchStrength[k] = 0.0f;
            }
            hand_state.Pinches = 0;
        }
    }

    logI("pinches: %d Strength: %.3f, %.3f, %.3f, %.3f", hand_state.Pinches,
         hand_state.PinchStrength[0], hand_state.PinchStrength[1],
         hand_state.PinchStrength[2], hand_state.PinchStrength[3]);

    hand_state.ClickStrength =
            std::max(std::max(hand_state.PinchStrength[0],
                              hand_state.PinchStrength[1]),
                     std::max(hand_state.PinchStrength[2],
                              hand_state.PinchStrength[3]));

    logI("click strength: %.3f", hand_state.ClickStrength);


    hand_state.PointerPose.Position.x =
            base[0] + offset_x * right[0] + offset_y * up[0];
    hand_state.PointerPose.Position.y =
            base[1] + offset_x * right[1] + offset_y * up[1];
    hand_state.PointerPose.Position.z =
            base[2] + offset_x * right[2] + offset_y * up[2];
    hand_state.PointerPose.Orientation.x = q[0];
    hand_state.PointerPose.Orientation.y = q[1];
    hand_state.PointerPose.Orientation.z = q[2];
    hand_state.PointerPose.Orientation.w = q[3];
    std::array<Pose_f, Hand_Pinch_Num> pinch_poses{};
    Pose_f aim{}, poke{}, grip{};
    map_openxr_poses(joints, pinch_poses, aim, poke, grip);
#if HT_PINCH_POSE_USE_POINTER
    for (int k = 0; k < Hand_Pinch_Num; ++k) {
        pinch_poses[k] = hand_state.PointerPose;
    }
#endif
    for (int k = 0; k < Hand_Pinch_Num; ++k) {
        hand_state.PinchPoseOpenxr[k] = pinch_poses[k];
    }
    hand_state.AimPoseOpenxr = aim;
    hand_state.PokePoseOpenxr = poke;
    hand_state.GripPoseOpenxr = grip;
    hand_state.GripSurfacePoseOpenxr = hand_state.GripPoseOpenxr;
    for (int k = 0; k < Hand_Pinch_Num; ++k) {
        hand_state.PinchActionValueOpenxr[k] = hand_state.PinchStrength[k];
        hand_state.PinchActionReadyOpenxr[k] =
                (hand_state.PinchStrength[k] >= kPinchOnThreshold);
    }
    hand_state.AimActionReadyOpenxr = true;
    hand_state.GripActionReadyOpenxr = true;
    hand_state.AimActionValueOpenxr = hand_state.AimActionReadyOpenxr ? 1.0f : 0.0f;
    hand_state.GripActionValueOpenxr = 0.0f;
    hand_state.HandScale = 1.0f;
    hand_state.HandConfidence = confidence_HIGH;
    for (int k = 0; k < 5; ++k) {
        hand_state.FingerConfidence[k] = confidence_HIGH;
    }
    hand_state.RequestedTimeStamp = timestamp_ms;
    hand_state.SampleTimeStamp = timestamp_ms;
    hand_state.OutputTimeStamp = timestamp_ms;
    hand_state.PoseType = (int16_t)HandPoseType::normal_pose;
    hand_state.HandType =
            (type == SkeletonType::HandRight ? HandRight : HandLeft);
    hand_state.ClickType = (int16_t)ClickType::nullClick;

    if (hand_state.Pinches != 0) {
        hand_state.ClickType = (int16_t)ClickType::pinchClick;
    }

    if (prev_frame &&
        ((is_right && prev_frame->has_right) ||
         (!is_right && prev_frame->has_left))) {
        const HandStateForAlg& prev =
                (type == SkeletonType::HandRight ? prev_frame->right
                                                 : prev_frame->left);
        float dt = (timestamp_ms - prev.SampleTimeStamp) / 1000.0f;
#if HT_ENABLE_DT_CLAMP
        if (dt < HT_DT_MIN || dt > HT_DT_MAX) {
            dt = -1.0f;
        }
#endif
        if (dt > 0) {
            std::array<HandJointsLocation, Hand_MaxBones> prev_bones{};
            for (int j = 0; j < Hand_MaxBones; ++j) {
                prev_bones[j] = prev.BonePose[j];
            }
            auto vel = calculate_kinematics(prev_bones, joints, dt);
            for (int j = 0; j < Hand_MaxBones; ++j) {
                hand_state.BonePoseVel[j] = vel[j];
            }
            hand_state.RootPoseVel.Orientation.x =
                    (joints[0].pose.Orientation.x - prev.RootPose.pose.Orientation.x) / dt;
            hand_state.RootPoseVel.Orientation.y =
                    (joints[0].pose.Orientation.y - prev.RootPose.pose.Orientation.y) / dt;
            hand_state.RootPoseVel.Orientation.z =
                    (joints[0].pose.Orientation.z - prev.RootPose.pose.Orientation.z) / dt;
            hand_state.RootPoseVel.Orientation.w =
                    (joints[0].pose.Orientation.w - prev.RootPose.pose.Orientation.w) / dt;
            hand_state.RootPoseVel.Position.x =
                    (joints[0].pose.Position.x - prev.RootPose.pose.Position.x) / dt;
            hand_state.RootPoseVel.Position.y =
                    (joints[0].pose.Position.y - prev.RootPose.pose.Position.y) / dt;
            hand_state.RootPoseVel.Position.z =
                    (joints[0].pose.Position.z - prev.RootPose.pose.Position.z) / dt;
        }
    }

    *out_state = hand_state;
    *out_is_right = is_right;

    return true;
}

void reverse_z_coords(std::vector<std::array<float, 3>>& coords) {
    for (auto& c : coords) {
        c[2] = -c[2];
    }
}

QVector3D calculate_palm_center(const QVector<QVector3D>& normImagePts) {
    QVector<QVector3D> points = {
        normImagePts[WRIST],
        normImagePts[INDEX_FINGER_MCP],
        normImagePts[MIDDLE_FINGER_MCP],
        normImagePts[RING_FINGER_MCP],
        normImagePts[PINKY_MCP]
    };
    QVector3D center = {0.0f, 0.0f, 0.0f};
    for (auto& p : points) {
        center += p;
    }
    center /= points.size();
    return center;
}
