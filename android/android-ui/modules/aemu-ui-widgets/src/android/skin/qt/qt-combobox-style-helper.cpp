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

#include "qt-combobox-style-helper.h"

#include <QAbstractItemView>
#include <QComboBox>
#include <QPainter>
#include <QStyle>
#include <QStyledItemDelegate>

namespace pico {
namespace {

constexpr char kStyleConfiguredPropertyName[] =
        "QtComboBoxStyleConfigured";
constexpr char kPopupViewPropertyName[] = "QtComboBoxPopupView";

class ComboBoxItemDelegate final : public QStyledItemDelegate {
public:
    ComboBoxItemDelegate(QComboBox* comboBox, QtComboBoxListView* view)
        : QStyledItemDelegate(view), mComboBox(comboBox), mView(view) {}

    void paint(QPainter* painter,
               const QStyleOptionViewItem& option,
               const QModelIndex& index) const override {
        // Keep the current item highlighted while allowing the mouse-over
        // item to use a separate palette color.
        const bool isCurrent =
                index.row() == mComboBox->currentIndex() &&
                index.column() == mComboBox->modelColumn();
        const bool isHovered = option.state & QStyle::State_MouseOver;

        QStyleOptionViewItem itemOption(option);
        itemOption.state &= ~(QStyle::State_Selected |
                              QStyle::State_MouseOver |
                              QStyle::State_HasFocus);
        itemOption.palette.setColor(
                QPalette::Text,
                isCurrent ? option.palette.color(QPalette::HighlightedText)
                          : option.palette.color(QPalette::Text));

        if (isCurrent || isHovered) {
            // Clamp style-sheet values to the item geometry before painting.
            const int maxInset =
                    qMin(option.rect.width(), option.rect.height()) / 2;
            const int inset =
                    qBound(0, mView->itemBackgroundInset(), maxInset);
            const QRect backgroundRect =
                    option.rect.adjusted(inset, inset, -inset, -inset);
            const QPalette::ColorRole backgroundRole =
                    isCurrent ? QPalette::Highlight : QPalette::AlternateBase;

            if (backgroundRect.isValid()) {
                const int maxRadius =
                        qMin(backgroundRect.width(),
                             backgroundRect.height()) /
                        2;
                const int radius =
                        qBound(0, mView->itemBackgroundRadius(), maxRadius);

                painter->save();
                painter->setBrush(option.palette.color(backgroundRole));
                painter->setPen(Qt::NoPen);
                painter->drawRoundedRect(backgroundRect, radius, radius);
                painter->restore();
            }
        }

        QStyledItemDelegate::paint(painter, itemOption, index);
    }

private:
    QComboBox* mComboBox;
    QtComboBoxListView* mView;
};

}  // namespace

void QtComboBoxStyleHelper::apply(QComboBox* comboBox) {
    if (!comboBox ||
        comboBox->property(kStyleConfiguredPropertyName).toBool()) {
        return;
    }

    comboBox->setProperty(kStyleConfiguredPropertyName, true);

    auto* view = new QtComboBoxListView(comboBox);
    comboBox->setView(view);
    view->setProperty(kPopupViewPropertyName, true);
    view->setMouseTracking(true);
    view->setSelectionMode(QAbstractItemView::SingleSelection);
    view->setItemDelegate(new ComboBoxItemDelegate(comboBox, view));
    view->window()->setWindowFlags(
            Qt::Popup | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint);
    view->window()->setAttribute(Qt::WA_TranslucentBackground);
}

}  // namespace pico
