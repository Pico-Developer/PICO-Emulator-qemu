// Copyright (C) 2026 ByteDance Ltd.
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
// http://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.

#ifndef QT_COMBOBOX_STYLE_HELPER_H
#define QT_COMBOBOX_STYLE_HELPER_H

#include <QListView>

class QComboBox;

namespace pico {

class QtComboBoxListView final : public QListView {
    Q_OBJECT
    // These properties are configured by the external Qt style sheet.
    Q_PROPERTY(int itemBackgroundInset READ itemBackgroundInset
                       WRITE setItemBackgroundInset)
    Q_PROPERTY(int itemBackgroundRadius READ itemBackgroundRadius
                       WRITE setItemBackgroundRadius)

public:
    explicit QtComboBoxListView(QWidget* parent = nullptr)
        : QListView(parent) {}

    int itemBackgroundInset() const { return mItemBackgroundInset; }
    void setItemBackgroundInset(int inset) {
        mItemBackgroundInset = qMax(0, inset);
    }

    int itemBackgroundRadius() const { return mItemBackgroundRadius; }
    void setItemBackgroundRadius(int radius) {
        mItemBackgroundRadius = qMax(0, radius);
    }

private:
    int mItemBackgroundInset = 2;
    int mItemBackgroundRadius = 6;
};

class QtComboBoxStyleHelper final {
public:
    QtComboBoxStyleHelper() = delete;

    // Applies the popup view, delegate, and positioning style to a combo box.
    static void apply(QComboBox* comboBox);
};

}  // namespace pico

#endif  // QT_COMBOBOX_STYLE_HELPER_H
