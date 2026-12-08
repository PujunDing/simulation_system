#pragma once
#include <QtCore>
#include <QtGui>
#include "network_activity.h"

struct DisplayState {
    qint64 tx = -1, source = -1;
    QString outcome;
    QSet<qint64> units;
};

struct ArrivalEvidence {
    qint64 first=-1, beforeClose=-1, last=-1, afterCloseCount=0;
    void receive(qint64 time,bool closed) {
        if(first<0)first=time;
        last=time;
        if(closed)++afterCloseCount;
        else beforeClose=time;
    }
};

struct WaitEvidence {
    QString startMode, mode;
    qint64 receiverDeadline=-1,originalUnits=-1,originalBytes=-1;
    qint64 history=-1,softDeadline=-1,checks=-1,extensions=0,extraUnits=0,extraBytes=0;
    QStringList decisions;
};

class Archive {
public:
    QString id, business, comparison, asset, codec, directory, launchScenario;
    qint64 endNs = 0, width = 0, height = 0;
    QList<QJsonObject> frames, queues;
    QJsonObject scenario;
    QList<QPair<qint64,QString>> marks;
    QSet<int> backgroundBins;
    QJsonObject summary;
    NetworkActivity networkActivity;
    QHash<qint64,QJsonArray> points;
    QHash<qint64,qsizetype> sourceGroupCounts;
    QHash<qint64,ArrivalEvidence> arrivals;
    QHash<qint64,WaitEvidence> waitChecks;
    QHash<qint64,QPair<QString,QString>> eyes;
    QString eyeSource;
    static Archive load(const QString& filename);
    void loadStereoPreview(const QString& filename);
    // Return local preview samples for a frame, reading at most one chunk on a cache miss.
    QJsonArray previewPoints(qint64 source) const;
    bool hasPointPreview() const { return !points.isEmpty() || !pointRefs.isEmpty(); }
    DisplayState at(qint64 time) const;
    bool cloud() const { return business == "vobree_uplink"; }
private:
    friend class LiveArchive;
    QJsonObject loadMediaAssets(const QDir& directory, const QJsonObject& refs);
    void loadPointPreview(const QString& path);
    QDir pointDir;
    QHash<qint64,QJsonObject> pointRefs;
    mutable QList<QPair<QString,QJsonArray>> pointCache;
    struct Event { qint64 t, tx, source, unit; QString kind; };
    QList<Event> events;
};
QJsonObject readObject(const QString& path);
