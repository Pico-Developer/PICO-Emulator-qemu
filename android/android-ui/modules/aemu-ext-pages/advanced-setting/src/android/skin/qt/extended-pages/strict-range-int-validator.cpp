/*
 * StrictRangeIntValidator implements bounded integer validation logic for
 * advanced settings text input fields.

 * Copyright (c) 2025 ByteDance Ltd. All rights reserved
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

#include "strict-range-int-validator.h"

StrictRangeIntValidator::StrictRangeIntValidator(int minValue,
                                                 int maxValue,
                                                 QObject* parent)
    : QValidator(parent), mMinValue(minValue), mMaxValue(maxValue) {}

QValidator::State StrictRangeIntValidator::validate(QString& input,
                                                    int& pos) const {
    Q_UNUSED(pos);

    if (input.isEmpty()) {
        return Intermediate;
    }

    for (const QChar& ch : input) {
        if (!ch.isDigit()) {
            return Invalid;
        }
    }

    bool ok = false;
    const int value = input.toInt(&ok);
    if (!ok) {
        return Invalid;
    }

    if (value > mMaxValue) {
        return Invalid;
    }

    if (value >= mMinValue) {
        return Acceptable;
    }

    return Intermediate;
}

void StrictRangeIntValidator::fixup(QString& input) const {
    bool ok = false;
    const int value = input.toInt(&ok);
    if (!ok || value < mMinValue) {
        input = QString::number(mMinValue);
        return;
    }

    if (value > mMaxValue) {
        input = QString::number(mMaxValue);
    }
}

int StrictRangeIntValidator::minValue() const {
    return mMinValue;
}

int StrictRangeIntValidator::maxValue() const {
    return mMaxValue;
}
