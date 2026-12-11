#pragma once

#include <cstdint>
#include <memory>

#include <QString>
#include <QVector>
#include <QVector3D>

class PinchClassifier {
public:
    // @brief Gesture state enumeration for the pinch state machine.
    enum class GestureState : uint8_t {
        Idle = 0,      // No active gesture
        Pressed = 1,   // Fingers are pinched together
        Dragging = 2,  // Long press has been activated
    };

    // @brief Persistent state object for a single gesture session.
    // Maintains frame-level state across successive evaluate() calls.
    struct State {
        bool pinching = false;                       // Whether fingers are currently pinched
        int release_count = 0;                       // Consecutive release frames counter
        int soft_release_count = 0;                  // Consecutive soft release frames during long press
        float last_d_norm = 1.0f;                    // Previous normalized distance
        float ready_peak_d_norm = 1.0f;              // Peak distance during ready state
        float pinch_min_d_norm = 1.0f;               // Minimum distance during current pinch
        int frame_count = 0;                         // Total frames processed
        GestureState gesture_state = GestureState::Idle; // Current gesture classification
        int64_t press_start_ms = -1;                 // Timestamp when pinch started
        int64_t ready_start_ms = -1;                 // Timestamp when ready state entered
        bool long_press_fired = false;               // Whether long press has been triggered
        bool suppress_next_release_click = false;    // Whether to suppress click on next release
        float d_norm_history[3] = {0};               // Sliding window of recent distances
        int d_norm_history_count = 0;                // Number of valid history entries
    };

    // @brief Result structure returned by each evaluate() call.
    // Contains classification output and generated event information.
    struct Result {
        bool ready = false;            // Whether the classifier is ready
        bool used = false;             // Whether the classifier result was used this frame
        bool ran_classifier = false;   // Whether the full classifier pipeline was executed
        bool touched_now = false;      // Whether a new touch event occurred this frame
        bool pinching = false;         // Current pinch state
        bool dragging = false;         // Whether in dragging (long press) state
        float classifier_prob = 0.0f;  // Raw classifier probability score
        float effective_prob = 0.0f;   // Effective probability after Z-gate filtering
        float d_norm = 0.0f;           // Normalized thumb-index distance
        float z_delta = 0.0f;          // Z-axis depth difference
        float z_delta_ratio = 0.0f;    // Normalized Z-axis depth ratio
        QString layer;                 // Classification layer identifier (e.g., "d_norm", "d_norm+z_gate")
        QString event_message;         // Generated event message (e.g., "EVENT: DOWN", "EVENT: CLICK dur_ms=120")
    };

    // @brief Constructs a new pinch classifier instance.
    PinchClassifier();

    // @brief Destroys the pinch classifier and releases resources.
    ~PinchClassifier();

    // @brief Initializes the classifier with runtime directory and configuration.
    // @param runtimeDir   Directory containing runtime configuration files.
    // @param errorMessage Output parameter for error description if initialization fails.
    // @return true if initialization succeeded and classifier is enabled, false otherwise.
    bool initialize(const QString& runtimeDir, QString* errorMessage);

    // @brief Checks if the classifier is ready to process gesture data.
    // @return true if the classifier has been successfully initialized and is enabled.
    bool isReady() const;

    // @brief Gets the name of the active classification provider.
    // @return Provider identifier string (e.g., "d_norm").
    QString activeProvider() const;

    // @brief Evaluates pinch gesture state from hand tracking landmarks and generates events.
    // This is the main entry point that processes raw landmark data, computes normalized
    // distances, applies Z-gate filtering, updates the gesture state machine, and produces
    // UI events such as DOWN, UP, CLICK, and LONG_PRESS.
    //
    // @param frameWidth    Width of the input video frame in pixels.
    // @param frameHeight   Height of the input video frame in pixels.
    // @param landmarks     3D hand landmark coordinates from the tracking model.
    // @param state         Pointer to persistent state for this gesture session.
    // @param timestampMs   Current timestamp in milliseconds.
    // @return Result object containing classification output and event information.
    Result evaluate(int frameWidth,
                    int frameHeight,
                    const QVector<QVector3D>& landmarks,
                    State* state,
                    int64_t timestampMs) const;

private:
    class Impl;
    std::unique_ptr<Impl> mImpl;
};
