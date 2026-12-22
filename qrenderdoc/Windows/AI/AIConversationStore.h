/******************************************************************************
 * The MIT License (MIT)
 *
 * Copyright (c) 2026 The RenderDoc Authors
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
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 ******************************************************************************/

#pragma once

#include <QByteArray>
#include <QString>

// Stores an opaque conversation payload for a single RDC or for the shared global history.
class AIConversationStore
{
public:
  static constexpr int MaximumPayloadBytes = 64 * 1024 * 1024;

  // An empty capture path refers to the global history. A missing backing file is a successful
  // load with an empty payload. Malformed/corrupt files fail and populate error when supplied.
  static bool Load(const QString &capturePath, QByteArray *payload, QString *error = 0);
  static bool Save(const QString &capturePath, const QByteArray &payload, QString *error = 0);

  // Normalizing an empty capture path returns the empty key for global history.
  static QString NormalizedCapturePath(const QString &capturePath);
  static QString StoragePathForCapture(const QString &capturePath);
};
