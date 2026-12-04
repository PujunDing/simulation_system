#pragma once

#include "frame_metrics.h"
#include <QWidget>
#include <functional>

class FrameTrendView final : public QWidget {
public:
    explicit FrameTrendView(QWidget *parent=nullptr);
    void bind(const Archive& archive);
    void seek(qint64 timeNs);
    void setComparisonScale(qint64 durationNs, double latencyMs);
    qint64 durationNs() const { return runEndNs; }
    double latencyCeilingMs() const { return latencyCeiling; }
    // Reports the frame's source ID and its close time on the archive's simulation clock.
    std::function<void(qint64 sourceId,qint64 timeNs)> onSeek;

protected:
    void paintEvent(QPaintEvent *) override;
    void mouseMoveEvent(QMouseEvent *) override;
    void mousePressEvent(QMouseEvent *) override;
    void leaveEvent(QEvent *) override;
    void keyPressEvent(QKeyEvent *) override;

private:
    struct Layout { QRectF latency, completeness; };
    QVector<FrameMetricSample> samples;
    qint64 cursorNs=0,runEndNs=0,sharedEndNs=0;
    double latencyCeiling=100,sharedLatency=0;
    qsizetype hover=-1;

    Layout chartLayout() const;
    qint64 timeScale() const;
    qsizetype nearest(qint64 timeNs) const;
    qsizetype selected() const;
    qreal pixel(qint64 timeNs,const QRectF& plot) const;
    qint64 timeAt(qreal x,const QRectF& plot) const;
    void refresh();
    void navigate(qsizetype index);
};
