#pragma once

#include "archive.h"
#include <limits>

class LiveArchive {
public:
    // Open a run's frozen inputs. The caller owns the archive, its presentation
    // state, and any widget bindings. Invalid or mismatched input throws.
    static LiveArchive load(const QString& manifestFilename);

    // Consume complete records through the given simulation-clock nanosecond.
    // Temporarily absent files and incomplete last lines remain pending.
    // Malformed complete records and invalid event ordering throw.
    bool poll(qint64 throughNs = std::numeric_limits<qint64>::max());
    bool pollNetwork();
    bool networkUnavailable() const { return networkFailed; }

    const Archive& archive() const { return data; }
    const DisplayState& display() const { return state; }
    qint64 timeNs() const { return clockNs; }

private:
    struct Source {
        qint64 totalBytes = 0;
        qint64 relativeDeadlineNs = 0;
        QHash<qint64, qint64> unitBytes;
    };

    Archive data;
    DisplayState state;
    QString journal, networkJournal;
    bool networkFailed = false;
    qint64 offset = 0;
    qint64 clockNs = 0;
    qint64 lastCloudDecision = -1;
    QHash<qint64, Source> media;
    QHash<qint64, QJsonObject> frames;

    void consume(const QJsonObject& event, qint64 stamp);
    void selectCloud(qint64 tx, const QJsonObject& row);
    void selectStereo(const QJsonObject& details, qint64 stamp);
};
