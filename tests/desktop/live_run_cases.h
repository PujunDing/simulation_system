#pragma once

#include "live_run.h"
#include <QtTest>

namespace live_test {

inline void write(const QString& path, const QByteArray& bytes, QIODevice::OpenMode mode = QIODevice::WriteOnly) {
    QFile file(path);
    QVERIFY(file.open(mode));
    QCOMPARE(file.write(bytes), qint64(bytes.size()));
}

inline QByteArray event(qint64 stamp, const QString& type, QJsonObject details = {},
                        qint64 tx = 0, qint64 source = 71) {
    return QJsonDocument(QJsonObject{{"sim_time_ns", stamp}, {"event_type", type},
        {"tx_frame_id", tx}, {"source_frame_id", source}, {"details", details}})
        .toJson(QJsonDocument::Compact) + '\n';
}

inline void manifest(const QDir& folder, bool cloud) {
    const auto business = cloud ? QString("vobree_uplink") : QString("webrtc_stereo_downlink");
    QJsonObject source{{"source_frame_id", 71}, {"generated_ns", 0}, {"hard_deadline_ns", 100}};
    if (cloud) {
        source["units"] = QJsonArray{QJsonObject{{"unit_id", 4}, {"length_bytes", 100}},
                                    QJsonObject{{"unit_id", 5}, {"length_bytes", 200}}};
    } else {
        source["encoded_bytes"] = 300;
    }
    const auto media = QJsonDocument(QJsonObject{{"business", business}, {"asset_id", "fixture"},
        {"codec", cloud ? "octree" : "h264"}, {"frames", QJsonArray{source}}}).toJson();
    write(folder.filePath("media.json"), media);
    const auto sha = QCryptographicHash::hash(media, QCryptographicHash::Sha256).toHex();
    const QJsonObject snapshot{{"business", business}, {"comparison", "fifo"},
        {"window", QJsonObject{{"end_ns", 150}, {"follow_up_ns", 20}}}};
    const QJsonObject inputs{{"schema_version", "1.0"}, {"run_id", "test"},
        {"business", business}, {"scenario", snapshot},
        {"media_manifest", QJsonObject{{"path", "media.json"}, {"sha256", QString::fromLatin1(sha)}}}};
    write(folder.filePath("live-inputs.json"), QJsonDocument(inputs).toJson());
}

inline void pointPreview(const QDir& folder, const QJsonObject& preview) {
    const auto data = QJsonDocument(preview).toJson();
    write(folder.filePath("preview.json"), data);
    const auto manifestPath = folder.filePath("live-inputs.json");
    auto inputs = readObject(manifestPath);
    inputs["preview_points"] = QJsonObject{{"path", "preview.json"},
        {"sha256", QString::fromLatin1(QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex())}};
    write(manifestPath, QJsonDocument(inputs).toJson());
}

} // namespace live_test

inline void checkLiveRunSplitLineAndOrder() {
    const QDir build(QDir(qEnvironmentVariable("SIM_PROJECT_ROOT")).filePath("build"));
    QTemporaryDir fixture(build.filePath("live-run-test-XXXXXX"));
    QVERIFY(fixture.isValid());
    const QDir folder(fixture.path());
    QVERIFY(folder.mkdir("native"));
    live_test::manifest(folder, true);
    const auto inputsPath = folder.filePath("live-inputs.json");
    const QJsonArray original{QJsonArray{1, 2, 3, 64, 65, 66, 4}};
    const QJsonArray shared{QJsonArray{4, 5, 6, 128, 129, 130, 4},
                            QJsonArray{7, 8, 9, 192, 193, 194, 5}};
    QJsonObject preview{{"frames", QJsonArray{
        QJsonObject{{"source_frame_id", 71}, {"points", original}},
        QJsonObject{{"source_frame_id", 72}, {"points", shared}}}}};
    live_test::pointPreview(folder, preview);
    QCOMPARE(LiveArchive::load(inputsPath).archive().points.value(71), original);

    preview["aliases"] = QJsonArray{QJsonArray{71, 91}};
    live_test::pointPreview(folder, preview);
    QVERIFY_THROWS_EXCEPTION(std::runtime_error, LiveArchive::load(inputsPath));

    preview["aliases"] = QJsonArray{QJsonArray{71, 72}, QJsonArray{72, 71}, QJsonArray{120, 72}};
    live_test::pointPreview(folder, preview);
    auto run = LiveArchive::load(folder.filePath("live-inputs.json"));
    QCOMPARE(run.archive().points.size(), 3);
    QCOMPARE(run.archive().points.value(71), shared);
    QCOMPARE(run.archive().points.value(72), original);
    QCOMPARE(run.archive().points.value(120), shared);
    QVERIFY(!run.poll());

    const auto chunkBytes = QJsonDocument(shared).toJson(QJsonDocument::Compact);
    const auto chunkName = QString("point-previews/1051.json");
    const auto chunkSha = QString::fromLatin1(QCryptographicHash::hash(chunkBytes, QCryptographicHash::Sha256).toHex());
    const QJsonObject chunkRef{{"path", chunkName}, {"sha256", chunkSha}};
    const QJsonObject chunkIndex{{"frames", QJsonArray{QJsonObject{{"source_frame_id", 1051}, {"points_ref", chunkRef}}}},
                                 {"aliases", QJsonArray{QJsonArray{71, 1051}, QJsonArray{72, 1051}}}};
    live_test::pointPreview(folder, chunkIndex);
    const auto lazy = LiveArchive::load(inputsPath).archive();
    QVERIFY(lazy.hasPointPreview());
    QVERIFY(lazy.points.isEmpty());
    QVERIFY(folder.mkdir("point-previews"));
    live_test::write(folder.filePath(chunkName), chunkBytes);
    QCOMPARE(lazy.previewPoints(71), shared);
    QCOMPARE(lazy.previewPoints(72), shared);
    live_test::write(folder.filePath(chunkName), "[]");
    QVERIFY(LiveArchive::load(inputsPath).archive().previewPoints(71).isEmpty());

    const auto journal = folder.filePath("native/live.ndjson");
    const auto release = live_test::event(10, "frame_released");
    const auto split = release.size()/2;
    live_test::write(journal, live_test::event(0, "frame_generated") + release.left(split));
    QVERIFY(run.poll());
    QCOMPARE(run.display().source, 71);
    QVERIFY(run.display().units.isEmpty());
    QCOMPARE(run.timeNs(), 0);
    QVERIFY(!run.poll());

    const auto delivery = QJsonObject{{"source_bytes", 100}, {"mode", "partial"}, {"unit_ids", QJsonArray{4}}};
    live_test::write(journal, release.mid(split) + live_test::event(20, "first_source_sent") +
        live_test::event(70, "frame_delivered", delivery) +
        live_test::event(70, "frame_closed", {{"reason", "deadline"}, {"delivered", true}}),
        QIODevice::Append);
    QVERIFY(run.poll(10));
    QCOMPARE(run.timeNs(), 10);
    QVERIFY(run.archive().frames.isEmpty());
    QVERIFY(run.poll());
    QCOMPARE(run.timeNs(), 70);
    QCOMPARE(run.archive().frames.size(), 1);
    QCOMPARE(run.archive().frames.first()["first_source_sent_ns"].toInteger(), 20);
    QCOMPARE(run.archive().frames.first()["total_source_bytes"].toInteger(), 300);
    QCOMPARE(run.archive().frames.first()["source_bytes"].toInteger(), 100);
    QVERIFY(run.display().units.isEmpty());
    QVERIFY(!run.poll());

    live_test::write(journal, live_test::event(75, "decode_ready"), QIODevice::Append);
    QVERIFY(run.poll());
    QCOMPARE(run.display().source, 71);
    QCOMPARE(run.display().units, QSet<qint64>{4});
    live_test::write(journal, live_test::event(74, "decode_ready"), QIODevice::Append);
    QVERIFY_THROWS_EXCEPTION(std::runtime_error, run.poll());
}

inline void checkLiveRunStereoDisplay() {
    const QDir build(QDir(qEnvironmentVariable("SIM_PROJECT_ROOT")).filePath("build"));
    QTemporaryDir fixture(build.filePath("live-stereo-test-XXXXXX"));
    QVERIFY(fixture.isValid());
    const QDir folder(fixture.path());
    QVERIFY(folder.mkdir("native"));
    live_test::manifest(folder, false);
    auto run = LiveArchive::load(folder.filePath("live-inputs.json"));
    const auto journal = folder.filePath("native/live.ndjson");

    live_test::write(journal, live_test::event(0, "frame_generated") +
        live_test::event(0, "display_slot", {{"outcome", "initial_wait"}}, -1, -1) +
        live_test::event(10, "frame_released") + live_test::event(20, "first_source_sent") +
        live_test::event(70, "frame_delivered", {{"source_bytes", 300}, {"mode", "complete"}}) +
        live_test::event(75, "decode_ready"));
    QVERIFY(run.poll());
    QCOMPARE(run.display().outcome, QString("initial_wait"));
    QVERIFY(run.archive().frames.isEmpty());

    QJsonObject slot{{"outcome", "new"}, {"displayed_tx_frame_id", 0}, {"displayed_source_frame_id", 71}};
    live_test::write(journal, live_test::event(80, "display_slot", slot, -1, -1), QIODevice::Append);
    QVERIFY(run.poll());
    QCOMPARE(run.display().outcome, QString("new"));
    QCOMPARE(run.display().tx, 0);
    QCOMPARE(run.display().source, 71);

    slot["outcome"] = "repeat";
    live_test::write(journal, live_test::event(90, "display_slot", slot, -1, -1) +
        live_test::event(100, "frame_closed", {{"reason", "complete"}, {"delivered", true}}),
        QIODevice::Append);
    QVERIFY(run.poll());
    QCOMPARE(run.display().outcome, QString("repeat"));
    QCOMPARE(run.display().source, 71);
    QCOMPARE(run.archive().frames.size(), 1);
    QCOMPARE(run.archive().frames.first()["delivered_ns"].toInteger(), 70);
    QCOMPARE(run.archive().frames.first()["frame_closed_ns"].toInteger(), 100);
}
