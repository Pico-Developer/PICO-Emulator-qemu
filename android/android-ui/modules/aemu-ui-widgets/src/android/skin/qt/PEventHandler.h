/*
 * PEventHandler for dispatching events in the PICO Emulator
 * Copyright (c) 2024 ByteDance Ltd. All rights reserved
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL
 * THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 */

#ifndef PEventHandler_H
#define PEventHandler_H

#include <QEvent>      // For QEvent types
#include <QMap>        // For mapping widgets to events
#include <QSet>        // For potential future use
#include <QWidget>     // Base class for UI components
#include <functional>  // For std::function

/**
 * @class PEventHandler
 * @brief Singleton class for managing event handling of QWidget instances.
 *
 * This class allows the registration of callback functions for specific events
 * on QWidget objects, enabling custom event processing and control over event
 * propagation.
 */
class PEventHandler : public QObject {
    Q_OBJECT
    Q_DISABLE_COPY_MOVE(PEventHandler)  // Prevent copy and move operations

public:
    /**
     * @brief Constructor with an optional parent QObject.
     * @param parent Optional parent QObject; defaults to nullptr.
     */
    explicit PEventHandler(QObject* parent = nullptr);

    /**
     * @brief Destructor to clean up resources.
     */
    ~PEventHandler() override;

    /**
     * @brief Retrieves the singleton instance.
     * @return Reference to the PEventHandler instance.
     */
    static PEventHandler& ref();

    /**
     * @brief Callback function type definition.
     * @param widget Pointer to the QWidget that triggered the event.
     * @param event Pointer to the QEvent that occurred.
     */
    using Callback = std::function<void(QWidget*, QEvent*)>;

    /**
     * @struct EventInfo
     * @brief Holds event callback and propagation control.
     */
    struct EventInfo {
        Callback callback;  ///< Callback to execute on event.
        bool propagate;     ///< Whether the event should propagate to parents.
    };

    /**
     * @brief Registers a widget for a specific event type with a callback.
     * @param widget Pointer to the QWidget to monitor.
     * @param eventType The QEvent type to handle.
     * @param callback The function to invoke on the event.
     * @param propagate Flag to allow event propagation (default is false).
     */
    void add(QWidget* widget,
             QEvent::Type eventType,
             Callback callback,
             bool propagate = false);

    /**
     * @brief Unregisters a widget for a specific event type.
     * @param widget Pointer to the QWidget to remove.
     * @param eventType The QEvent type to stop handling.
     */
    void remove(QWidget* widget, QEvent::Type eventType);

protected:
    /**
     * @brief Processes events for monitored QObject instances.
     * @param watched Pointer to the QObject being monitored.
     * @param event Pointer to the QEvent being processed.
     * @return true if the event was handled, false otherwise.
     */
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    /**
     * @brief Maps widgets to their event types and corresponding EventInfo.
     */
    QMap<QWidget*, QMap<QEvent::Type, EventInfo>> callbackMap_;
};

#endif  // PEventHandler_H
