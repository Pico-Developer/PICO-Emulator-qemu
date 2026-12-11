#ifndef HAND_REQUEST_HANDLER_H
#define HAND_REQUEST_HANDLER_H

#include "android/skin/qt/hand-input/synthetic-hand-input.h"

#if ENABLE_HANDTRACKING

// Server-owned pose and timeline caches. Request parsing stays in the hand handler.
// ---------------------------------------------------------------------------
// Named hand pose registry (hand_pose/put | get | list | delete).  A pose is
// one immutable 26-joint OpenXR-order frame stored once and referenced by id
// from sequence/timeline keyframes or set_synthetic_hand_frame, so an agent
// does not resend the same joints on every beat.  The registry is generic:
// the optional `hand` label is metadata only; left/right geometry is owned by
// the caller (hand-template-kit).  Entries are TTL + capacity bounded.
// ---------------------------------------------------------------------------
struct HandPoseEntry {
    QString poseId;
    QString hand;
    std::shared_ptr<const SyntheticHandInput::JointPoses> poses;
    qint64 createdAtMs = 0;
    qint64 lastAccessMs = 0;
    int useCount = 0;
    QString version;
};
// ---------------------------------------------------------------------------
// Chunked hand timeline sessions: hand_timeline/create | append | commit |
// discard.  This is a transport-only builder that lets an agent upload a long
// multi-phase hand timeline over several <=64KiB JSON requests.  Chunk
// keyframes use the same fields/semantics as inject_hand_sequence; on commit
// the merged tracks are passed unchanged to SyntheticHandInput::startSequence
// so sampling, lease and release stay on the verified sequence path.  The
// builder is generic (26 OpenXR joints + normalized anchor); it carries no
// application-specific hand/prop semantics.
// ---------------------------------------------------------------------------
struct HandTimelineSession {
    QString id;
    double playbackRate = 1.0;
    qint64 createdAtMs = 0;
    qint64 lastAccessMs = 0;
    int totalKeyframes = 0;
    int revision = 0;
    QHash<QString, SyntheticHandInput::Track> tracks;
};
class HandAuthoringStore {
public:
    QHash<QString, HandPoseEntry> poses;
    QHash<QString, HandTimelineSession> timelines;
    quint64 timelineSerial = 0;

    int totalKeyframes() const {
        int total = 0;
        for (const HandTimelineSession& session : timelines) {
            total += session.totalKeyframes;
        }
        return total;
    }
};

#endif  // ENABLE_HANDTRACKING

#endif  // HAND_REQUEST_HANDLER_H
