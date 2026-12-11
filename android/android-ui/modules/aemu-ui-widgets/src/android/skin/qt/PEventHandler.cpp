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

#include "PEventHandler.h"

PEventHandler::PEventHandler(QObject* parent) : QObject(parent) {}

PEventHandler::~PEventHandler() {
    callbackMap_.clear();
}

PEventHandler& PEventHandler::ref() {
    static PEventHandler instance;
    return instance;
}

void PEventHandler::add(QWidget* widget,
                        QEvent::Type eventType,
                        Callback callback,
                        bool propagate) {
    // Check and install event filter on first addition
    if (!callbackMap_.contains(widget)) {
        callbackMap_[widget] = QMap<QEvent::Type, EventInfo>();
        widget->installEventFilter(this);
    }

    // Add or update the event information for the specified event type
    callbackMap_[widget][eventType] = {callback, propagate};
}

void PEventHandler::remove(QWidget* widget, QEvent::Type eventType) {
    // Remove the event info for the specified widget and event type
    if (callbackMap_.contains(widget)) {
        callbackMap_[widget].remove(eventType);
        if (callbackMap_[widget].isEmpty()) {
            callbackMap_.remove(widget);
            widget->removeEventFilter(this);
        }
    }
}

bool PEventHandler::eventFilter(QObject* watched, QEvent* event) {
    auto* widget = qobject_cast<QWidget*>(watched);
    if (widget && callbackMap_.contains(widget)) {
        const auto& eventMap = callbackMap_[widget];
        if (eventMap.contains(event->type())) {
            const EventInfo& entry = eventMap[event->type()];

            // Call the registered callback
            entry.callback(widget, event);

            // Return true to stop propagation
            return !entry.propagate;
        }
    }
    return QObject::eventFilter(watched, event);
}
