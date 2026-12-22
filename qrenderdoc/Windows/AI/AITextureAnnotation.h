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

#include <QCoreApplication>
#include <QImage>
#include <QJsonObject>
#include <QWidget>
#include <functional>

class AIAnnotationCanvas;
class QGridLayout;
class QLabel;

// An immutable display snapshot plus a separate vector overlay. No drawing touches replay data.
class AITextureAnnotation : public QWidget
{
  Q_DECLARE_TR_FUNCTIONS(AITextureAnnotation)
public:
  using Accept = std::function<bool(const QImage &, const QImage &, const QJsonObject &)>;
  AITextureAnnotation(const QImage &image, const QString &title, const QJsonObject &context,
                      Accept accept, std::function<void()> close, QWidget *parent = NULL);
  // A rejected draft stays open for retry. Submitting cleared saved marks removes their pair.
  bool CommitMarks();
  // Preserve the live texture's apparent size and position, in global logical pixels.
  void SetImageViewRect(const QRectF &globalImageRect);

protected:
  void resizeEvent(QResizeEvent *event) override;

private:
  AIAnnotationCanvas *m_Canvas = NULL;
  QGridLayout *m_Header = NULL;
  QWidget *m_Toolbar = NULL;
  QLabel *m_Hint = NULL;
  QJsonObject m_Context;
  Accept m_Accept;
  std::function<void()> m_Close;
};
