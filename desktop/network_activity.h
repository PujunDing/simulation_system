#pragma once

#include <QtCore>
#include <array>

struct HopActivity {
    qint64 txBytes = 0, rxBytes = 0, receiveErrors = 0, queueDrops = 0, queuePeakBytes = 0;
};

struct ActivityWindow {
    qint64 startNs = 0, endNs = 0;
    std::array<HopActivity, 3> uplink, downlink;
    bool background = false;
};

class NetworkActivity {
public:
    // Incrementally consume windows from this run only. The writer can leave an
    // incomplete final line during live operation. An invalid complete line throws.
    bool read(const QString& filename, const QString& runId, qint64 endNs, bool live);
    const ActivityWindow *at(qint64 cursorNs) const;
    const QList<ActivityWindow>& windows() const { return data; }

private:
    qint64 offset = 0;
    QList<ActivityWindow> data;
};
