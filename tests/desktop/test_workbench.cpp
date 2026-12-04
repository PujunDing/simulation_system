#include "workbench.h"
#include "scenarios.h"
#include <QtTest>

class DesktopCheck : public QObject {
    Q_OBJECT
    const QString root=QDir(qEnvironmentVariable("SIM_PROJECT_ROOT")).absolutePath();
    const QString python=qEnvironmentVariable("SIM_WORKBENCH_PYTHON","D:/AppData/miniconda3/envs/py311/python.exe");
private slots:
    void headMotionPresetsAreMeasuredVideoChoices() {
        // R03/T06: discover both codec presets and keep the existing default selection.
        QTemporaryDir fixture(root+"/build/head-motion-menu-XXXXXX");
        QVERIFY(fixture.isValid());
        QVERIFY(QDir(fixture.path()).mkpath("configs/webrtc"));
        const auto base=root+"/configs/webrtc/scenario-measured-h264.json";
        const auto folder=fixture.path()+"/configs/webrtc/";
        for (const auto& name : {"scenario-measured-h264.json", "scenario-head-motion-h264.json",
                                 "scenario-head-motion-h265.json"}) {
            QVERIFY(QFile::copy(base,folder+name));
        }

        const auto choices=scenarioChoices(fixture.path(),"webrtc_stereo_downlink");
        QCOMPARE(choices.size(),3);
        QVERIFY(choices.first().path.endsWith("/scenario-measured-h264.json"));
        QVERIFY(choices.first().preferred);
        QCOMPARE(choices[1].label,QStringLiteral("快速转头 · H.264"));
        QCOMPARE(choices[2].label,QStringLiteral("快速转头 · H.265"));
        for (const auto& choice : choices) {
            QCOMPARE(choice.group,QStringLiteral("实测双目码流"));
        }
    }
    void actualHeadMotionStereoPreview() {
        // T07: the receiver's display event selects both decoded eyes of the same moving source frame.
        Workbench window(root,python);
        window.resize(1220,800);
        window.show();
        auto *business=window.findChild<QComboBox*>("businessChoice");
        auto *source=window.findChild<QComboBox*>("scenarioChoice");
        auto *network=window.findChild<QComboBox*>("environmentChoice");
        QVERIFY(business && source && network);
        business->setCurrentIndex(business->findData("webrtc_stereo_downlink"));
        const int hevc=source->findData(root+"/configs/webrtc/scenario-head-motion-h265.json");
        QVERIFY(hevc>=0);
        source->setCurrentIndex(hevc);
        QVERIFY(source->currentText().contains("快速转头"));
        network->setCurrentIndex(network->findData("high400"));

        QSignalSpy ready(&window,&Workbench::archiveOpened);
        QTest::mouseClick(window.findChild<QPushButton*>("start"),Qt::LeftButton);
        QTRY_COMPARE_WITH_TIMEOUT(ready.count(),1,120000);
        const auto& archive=*window.primary->archive;
        QCOMPARE(archive.codec,QString("h265"));
        QVERIFY(archive.asset.startsWith("head-motion-"));
        QCOMPARE(archive.summary["network_condition"].toObject()["paper_environment"].toString(),
                 QString("high400"));
        QVERIFY(archive.eyeSource.contains("实测码流"));

        constexpr qint64 peakTurnSourceId=62;
        for (const auto& frame : archive.frames) {
            const auto sourceId=frame["source_frame_id"].toInteger();
            // The second yaw sweep reaches its peak speed at about 2.06 s.
            if (sourceId!=peakTurnSourceId) continue;
            QVERIFY(frame["first_display_ns"].isDouble());
            window.seek(frame["first_display_ns"].toInteger());
            QCOMPARE(window.primary->media->current().source,sourceId);
            const auto eyes=archive.eyes.value(sourceId);
            const QImage left(eyes.first),right(eyes.second);
            QVERIFY(!left.isNull() && !right.isNull());
            QCOMPARE(left.size(),right.size());
            QVERIFY(left!=right);
            QTest::qWait(25);
            QVERIFY(window.grab().save(root+"/build/desktop-qt6/qt-head-motion-turn.png"));
            return;
        }
        QFAIL("The fast-turn source frame is missing from the archive");
    }
    void independentMediaAndEnvironmentSelectors() {
        Workbench window(root,python);
        window.resize(1220,800);
        window.show();
        auto *business=window.findChild<QComboBox*>("businessChoice");
        auto *source=window.findChild<QComboBox*>("scenarioChoice");
        auto *network=window.findChild<QComboBox*>("environmentChoice");
        QVERIFY(business && source && network);
        const auto catalog=readObject(root+"/configs/vobree/environments/catalog.json")["entries"].toArray();
        QCOMPARE(network->count(),catalog.size()+1);
        for(const auto& env:catalog)
            QVERIFY(network->findData(env.toObject()["id"].toString())>=0);
        business->setCurrentIndex(business->findData("webrtc_stereo_downlink"));
        QVERIFY(source->currentData().toString().endsWith("/scenario-measured-h264.json"));
        auto *info=window.findChild<QLabel*>("profileInfo");
        const auto original=source->currentData();
        network->setCurrentIndex(network->findData("step400"));
        QCOMPARE(source->currentData(),original);
        QVERIFY(info->text().contains("下行"));
        QVERIFY(info->text().contains("轨迹阶跃"));
        auto *offset=window.findChild<QComboBox*>("pathOffset");
        QVERIFY(offset && offset->isVisible());
        QCOMPARE(offset->count(),3);offset->setCurrentIndex(1);
        QCOMPARE(offset->currentData().toLongLong(),49800LL);
        QVERIFY(info->text().contains("轨迹起点 49800 ms"));
        business->setCurrentIndex(business->findData("vobree_uplink"));
        QCOMPARE(network->currentData().toString(),QString("step400"));
        QCOMPARE(offset->currentData().toLongLong(),49800LL);
        QVERIFY(info->text().contains("采集端 → R1"));
        business->setCurrentIndex(business->findData("webrtc_stereo_downlink"));
        QCOMPARE(network->currentData().toString(),QString("step400"));
        QCOMPARE(offset->currentData().toLongLong(),49800LL);
        const int hevc=source->findData(root+"/configs/webrtc/scenario-measured-h265.json");
        QVERIFY(hevc>=0);
        source->setCurrentIndex(hevc);
        QCOMPARE(network->currentData().toString(),QString("step400"));
        QCOMPARE(offset->currentData().toLongLong(),49800LL);
        QVERIFY(info->text().contains("h265",Qt::CaseInsensitive));
        QVERIFY(info->text().contains("3840 × 2160"));
        QCoreApplication::processEvents();
        QVERIFY(window.grab().save(root+"/build/desktop-qt6/qt-cupertino-setup.png"));
        QSignalSpy loaded(&window,&Workbench::archiveOpened);
        window.start();QTRY_COMPARE_WITH_TIMEOUT(loaded.count(),1,120000);
        auto frozen=readObject(window.primary->archive->launchScenario);
        QCOMPARE(frozen["paper_environment"].toString(),QString("step400"));
        QCOMPARE(frozen["path_offset_ms"].toInteger(),49800LL);
        QCOMPARE(frozen["network"].toObject()["bottleneck_direction"].toString(),QString("downlink"));
        QCOMPARE(window.primary->archive->codec,QString("h265"));
        QVERIFY(window.primary->heading->text().contains("step400"));
        QVERIFY(window.primary->heading->text().contains("49800 ms"));
        QVERIFY(window.primary->archive->eyeSource.contains("实测码流"));
        QCOMPARE(network->currentIndex(),0);QVERIFY(!offset->isVisible());
        bool displayed=false;
        for(auto row:window.primary->archive->frames){
            if(!row["first_display_ns"].isDouble())continue;
            window.seek(row["first_display_ns"].toInteger());
            const auto state=window.primary->media->current();
            QVERIFY(window.primary->archive->eyes.contains(state.source));
            displayed=true;break;
        }
        QVERIFY(displayed);
        QCoreApplication::processEvents();
        auto *tabs=window.primary->findChild<QTabWidget*>();
        QTRY_VERIFY(tabs->geometry().top()>window.primary->metrics->geometry().bottom());
        QVERIFY(window.primary->source->geometry().bottom()<window.primary->height());
        QVERIFY(window.grab().save(root+"/build/desktop-qt6/qt-cupertino-vr.png"));
        window.resize(1024,720);QCoreApplication::processEvents();
        QVERIFY(window.width()<=1024);
        QVERIFY(window.height()<=720);
        QVERIFY(tabs->geometry().top()>window.primary->metrics->geometry().bottom());
        const auto hevcArchive=window.primary->archive->directory+"/result.json";
        // Run again without touching controls: the frozen file and its offset are authoritative.
        window.start();QTRY_COMPARE_WITH_TIMEOUT(loaded.count(),2,120000);
        auto repeat=readObject(window.primary->archive->launchScenario);
        QCOMPARE(repeat["network"],frozen["network"]);
        QCOMPARE(repeat["path_offset_ms"],frozen["path_offset_ms"]);
        QCOMPARE(repeat["media_manifest"].toObject()["sha256"],frozen["media_manifest"].toObject()["sha256"]);
        source->setCurrentIndex(source->findData(original));
        QCOMPARE(network->currentData().toString(),QString("step400"));
        QCOMPARE(offset->currentData().toLongLong(),49800LL);
        window.start();QTRY_COMPARE_WITH_TIMEOUT(loaded.count(),3,120000);
        auto other=readObject(window.primary->archive->launchScenario);
        QCOMPARE(other["network"],frozen["network"]);
        QCOMPARE(other["path_offset_ms"],frozen["path_offset_ms"]);
        QCOMPARE(window.primary->archive->codec,QString("h264"));
        business->setCurrentIndex(business->findData("vobree_uplink"));
        QCOMPARE(network->currentData().toString(),QString("step400"));
        QCOMPARE(offset->currentData().toLongLong(),49800LL);
        // An explicitly opened archive replaces the user's prior comparison setup.
        window.openArchive(hevcArchive);QTRY_COMPARE_WITH_TIMEOUT(loaded.count(),4,120000);
        QCOMPARE(network->currentIndex(),0);
        source->setCurrentIndex(source->findData(original));
        QCOMPARE(network->currentIndex(),0);
    }
    void actualRunAndComparison() {
        Workbench w(root,python); w.show();
        w.setScenario(root+"/configs/webrtc/scenario.json");
        QSignalSpy loaded(&w,&Workbench::archiveOpened);
        QTest::mouseClick(w.findChild<QPushButton*>("start"),Qt::LeftButton);
        QTRY_COMPARE_WITH_TIMEOUT(loaded.count(),1,90000);
        QString firstRun=w.runId();
        QCOMPARE(w.primary->archive->business,QString("webrtc_stereo_downlink"));
        w.seek(0); QCOMPARE(w.primary->media->current().outcome,QString("initial_wait"));
        w.seek(44444444); QCOMPARE(w.primary->media->current().tx,0);
        w.seek(70000000);QCOMPARE(w.primary->media->current().outcome,QString("repeat"));
        auto *play=w.findChild<QPushButton*>("play");
        QTest::mouseClick(play,Qt::LeftButton); QTest::qWait(20); QTest::mouseClick(play,Qt::LeftButton);
        qint64 paused=w.cursor(); QTest::qWait(25);QCOMPARE(w.cursor(),paused);
        w.setScenario(root+"/configs/webrtc/scenario.json");
        for(auto *box:w.findChildren<QComboBox*>()){int row=box->findData("A_fifo");if(row>=0)box->setCurrentIndex(row);}
        w.start();QTRY_COMPARE_WITH_TIMEOUT(loaded.count(),2,90000);
        w.openArchive(root+"/runs/"+firstRun+"/result.json",true);
        QTRY_COMPARE_WITH_TIMEOUT(loaded.count(),3,60000);
        w.seek(88888888);
        QCOMPARE(w.primary->media->current().tx,w.secondary->media->current().tx);
        QCOMPARE(w.primary->media->current().source,w.secondary->media->current().source);
        QVERIFY(!w.secondary->isHidden());
        QCoreApplication::processEvents();
        QVERIFY(w.secondary->width()>250);
        QVERIFY(!w.primary->archive->eyes.isEmpty());
        QVERIFY(w.grab().save(root+"/build/desktop-qt6/qt-stereo-comparison.png"));

        w.primary->tabs->setCurrentWidget(w.primary->trends);
        QCOMPARE(w.secondary->tabs->currentWidget(),w.secondary->trends);
        QComboBox *alignment=nullptr;
        for(auto *candidate:w.findChildren<QComboBox*>())
            if(candidate->findText("同一源帧")>=0)alignment=candidate;
        QVERIFY(alignment);
        alignment->setCurrentIndex(alignment->findText("同一源帧"));
        w.seek(0);
        QTest::keyClick(w.secondary->trends,Qt::Key_Right);
        const auto primaryPoint=frameMetricSamples(*w.primary->archive).first();
        QCOMPARE(w.cursor(),primaryPoint.timeNs);
        QVERIFY(w.primary->trends->accessibleDescription().contains("100.0%"));
        QVERIFY(w.secondary->trends->accessibleDescription().contains("100.0%"));
        w.primary->tabs->setCurrentWidget(w.primary->media);
        QCOMPARE(w.secondary->tabs->currentWidget(),w.secondary->media);
    }
    void rerunArchivedInputsWithDuplicateScenarioId() {
        const QString ordinaryPath=root+"/configs/webrtc/scenario.json";
        auto ordinary=readObject(ordinaryPath);
        auto alternate=readObject(root+"/configs/webrtc/scenario-late.json");
        alternate["scenario_id"]=ordinary["scenario_id"];
        auto network=alternate["network"].toObject();
        auto lane=network["downlink"].toObject();auto core=lane["core"].toObject();
        core["capacity_mbps"]=43;lane["core"]=core;network["downlink"]=lane;alternate["network"]=network;
        QTemporaryDir inputs(root+"/build/desktop-qt6/duplicate-XXXXXX");QVERIFY(inputs.isValid());
        QFile custom(inputs.filePath("alternative.json"));
        QVERIFY(custom.open(QIODevice::WriteOnly));custom.write(QJsonDocument(alternate).toJson());custom.close();

        Workbench w(root,python);w.show();QSignalSpy loaded(&w,&Workbench::archiveOpened);
        auto *start=w.findChild<QPushButton*>("start");QVERIFY(start);
        w.setScenario(custom.fileName());QTest::mouseClick(start,Qt::LeftButton);
        QTRY_COMPARE_WITH_TIMEOUT(loaded.count(),1,90000);
        const QString originalDir=QDir(root+"/runs/"+w.runId()).absolutePath();
        const QString frozen=originalDir+"/worker-scenario.json";
        const auto previous=readObject(frozen);
        auto selectedFrozen=[&]{
            for (auto *box:w.findChildren<QComboBox*>())
                if (QFileInfo(box->currentData().toString()).absoluteFilePath()==frozen)return true;
            return false;
        };
        auto hasProfile=[&](const QString& codec, const QString& speed){
            for(auto *label:w.findChildren<QLabel*>())
                if(label->text().contains(codec,Qt::CaseInsensitive) && label->text().contains(speed))return true;
            return false;
        };
        w.setScenario(ordinaryPath);
        QVERIFY(hasProfile("h264","50 Mbps"));
        w.openArchive(originalDir+"/result.json");
        QTRY_COMPARE_WITH_TIMEOUT(loaded.count(),2,60000);
        QVERIFY(hasProfile("h265","43 Mbps"));
        QVERIFY(selectedFrozen());
        // Clicking Run must use the archive selected above, even after its design file leaves.
        QVERIFY(custom.remove());
        QTest::mouseClick(start,Qt::LeftButton);
        QTRY_COMPARE_WITH_TIMEOUT(loaded.count(),3,90000);
        const auto replay=readObject(root+"/runs/"+w.runId()+"/worker-scenario.json");
        QCOMPARE(replay["media_manifest"].toObject()["sha256"],previous["media_manifest"].toObject()["sha256"]);
        QCOMPARE(replay["endpoint_config"].toObject()["sha256"],previous["endpoint_config"].toObject()["sha256"]);
        QCOMPARE(replay["network"],previous["network"]);
        QCOMPARE(replay["codec_timing"],previous["codec_timing"]);
        // A file selected directly gets the same archive-relative media resolution.
        w.setScenario(ordinaryPath);w.setScenario(frozen);QVERIFY(hasProfile("h265","43 Mbps"));

        QTemporaryDir legacy(root+"/build/desktop-qt6/legacy-XXXXXX");QVERIFY(legacy.isValid());
        auto index=readObject(originalDir+"/result.json");
        auto files=index["artifacts"].toObject();
        files.remove("worker_scenario");files.remove("stereo_preview");
        for (auto it=files.begin();it!=files.end();++it) {
            auto relative=it.value().toObject()["path"].toString();
            auto dest=legacy.filePath(relative);
            QVERIFY(QDir().mkpath(QFileInfo(dest).absolutePath()));
            QVERIFY(QFile::copy(QDir(originalDir).filePath(relative),dest));
        }
        index["artifacts"]=files;
        QFile legacyIndex(legacy.filePath("result.json"));
        QVERIFY(legacyIndex.open(QIODevice::WriteOnly));legacyIndex.write(QJsonDocument(index).toJson());legacyIndex.close();
        w.openArchive(legacyIndex.fileName());QTRY_COMPARE_WITH_TIMEOUT(loaded.count(),4,60000);
        QCOMPARE(w.primary->archive->launchScenario,QFileInfo(legacy.filePath("scenario.json")).canonicalFilePath());
        QVERIFY(hasProfile("h265","43 Mbps"));
    }
    void paperProfilesAndBackgroundOverride() {
        Workbench w(root,python);w.show();
        auto *menu=w.findChild<QComboBox*>("scenarioChoice");
        auto *profile=w.findChild<QLabel*>("profileInfo");
        auto *extra=w.findChild<QDoubleSpinBox*>("extraBackground");
        auto *waiting=w.findChild<QComboBox*>("waitMode");auto *grace=w.findChild<QSpinBox*>("receiveGrace");
        auto *cost=w.findChild<QComboBox*>("waitCost");
        QVERIFY(menu && profile && extra && waiting && grace && cost);
        QCOMPARE(cost->count(),5);QCOMPARE(cost->currentData().toDouble(),.001);QVERIFY(cost->isVisible());
        for(double lambda:{.0005,.00075,.001,.0015,.002})QVERIFY(cost->findData(lambda)>=0);
        QCOMPARE(waiting->currentData().toString(),QString("adaptive"));QCOMPARE(grace->value(),0);
        QCOMPARE(grace->maximum(),50);QVERIFY(!grace->isEnabled());
        waiting->setCurrentIndex(waiting->findData("hold_to_deadline"));QVERIFY(grace->isEnabled());QVERIFY(!cost->isVisible());grace->setValue(20);
        waiting->setCurrentIndex(waiting->findData("adaptive"));QVERIFY(!grace->isEnabled());QCOMPARE(grace->value(),0);
        auto catalog=readObject(root+"/configs/vobree/environments/catalog.json");
        QCOMPARE(catalog["entries"].toArray().size(),8);
        auto dir=QDir(root+"/configs/vobree/environments");
        auto *network=w.findChild<QComboBox*>("environmentChoice");QVERIFY(network);
        for(auto e:catalog["entries"].toArray()){
            auto item=e.toObject();int i=network->findData(item["id"].toString());
            QVERIFY(i>=0);QCOMPARE(network->itemText(i),item["label"].toString());
        }
        QVERIFY(menu->findData(QFileInfo(root+"/configs/vobree/continuous/scenario-mid280.json").absoluteFilePath())>=0);
        QVERIFY(menu->currentData().toString().endsWith("environments/scenario-mid280.json"));
        QVERIFY(profile->text().contains("额外背景 关闭"));QVERIFY(profile->text().contains("IID 3%"));
        QVERIFY(profile->text().contains("乱序 0.4%"));QVERIFY(profile->text().contains("基础传播 RTT"));
        auto reference=readObject(menu->currentData().toString());
        auto end=reference["window"].toObject()["end_ns"].toInteger();
        QVERIFY(profile->text().contains(QString("观测 [0, %1) ms").arg(end/1.e6)));QCOMPARE(extra->value(),0.);
        w.setScenario(QFileInfo(dir.filePath("scenario-step400.json")).absoluteFilePath());
        QVERIFY(profile->text().contains("轨迹阶跃"));
        w.setScenario(QFileInfo(dir.filePath("scenario-burst320.json")).absoluteFilePath());
        QVERIFY(profile->text().contains("GE4"));
        w.setScenario(QFileInfo(dir.filePath("scenario-mid280.json")).absoluteFilePath());
        waiting->setCurrentIndex(waiting->findData("hold_to_deadline"));grace->setValue(20);
        extra->setValue(12.5);QVERIFY(profile->text().contains("额外背景竞争压力测试"));QVERIFY(profile->text().contains("12.5 Mbps"));
        QSignalSpy loaded(&w,&Workbench::archiveOpened);
        QTest::mouseClick(w.findChild<QPushButton*>("start"),Qt::LeftButton);
        QTRY_COMPARE_WITH_TIMEOUT(loaded.count(),1,120000);
        auto frozen=readObject(w.primary->archive->launchScenario);
        QCOMPARE(frozen["network"].toObject()["background"].toObject()["offered_mbps"].toDouble(),12.5);
        QCOMPARE(frozen["network"].toObject()["background"].toObject()["packet_bytes"].toInteger(),1000LL);
        const auto legacyContext=archiveNetworkCondition(root,frozen);
        QCOMPARE(legacyContext["paper_environment"].toString(),QString("mid280"));
        QCOMPARE(legacyContext["background_mode"].toString(),QString("constant"));
        QCOMPARE(legacyContext["background_mbps"].toDouble(),12.5);
        QVERIFY(w.primary->heading->text().contains("背景 12.5 Mbps"));
        QCOMPARE(frozen["receiver_wait"].toObject()["mode"].toString(),QString("hold_to_deadline"));
        QCOMPARE(frozen["receiver_wait"].toObject()["extra_ns"].toInteger(),20000000LL);
        QCOMPARE(waiting->currentData().toString(),QString("hold_to_deadline"));QCOMPARE(grace->value(),20);
        bool testedLate=false;
        for(auto f:w.primary->archive->frames) {
            if(!f["delivered_ns"].isDouble() || f["delivered_ns"].toInteger()<=f["hard_deadline_ns"].toInteger())continue;
            w.seek(f["frame_closed_ns"].toInteger());
            if(w.primary->media->current().tx!=f["tx_frame_id"].toInteger())continue;
            QVERIFY(w.primary->state->text().contains("原截止后交付"));
            QVERIFY(w.primary->state->text().contains("原截止前交付应用的源字节 0.00%"));
            QCOMPARE(w.primary->media->current().units.size(),f["unit_ids"].toArray().size());
            const auto files=readObject(w.primary->archive->directory+"/result.json")["artifacts"].toObject();
            QVERIFY(files.contains("wait_trace"));
            QFile trace(QDir(w.primary->archive->directory).filePath(files["wait_trace"].toObject()["path"].toString()));
            QVERIFY(trace.open(QIODevice::ReadOnly));const auto names=trace.readLine().trimmed().split(',');
            while(!trace.atEnd()){
                auto cells=trace.readLine().trimmed().split(',');
                auto cell=[&](const char* key){return cells.value(names.indexOf(key));};
                if(cell("tx_frame_id").toLongLong()!=f["tx_frame_id"].toInteger() || cell("event")!="close")continue;
                const auto bytes=cell("recovered_by_original_deadline_bytes").toLongLong();
                if(!bytes)break;
                const auto groups=cell("recovered_by_original_deadline_units").toLongLong();
                const QString recovered=QString("原截止时接收端已恢复 %1%（%2 B） · %3 / ")
                    .arg(100.*bytes/f["total_source_bytes"].toInteger(),0,'f',2).arg(QLocale().toString(bytes)).arg(groups);
                QVERIFY(w.primary->state->text().contains(recovered));
                const auto limit=cell("receiver_deadline_ns").toLongLong();
                QCOMPARE(limit,f["hard_deadline_ns"].toInteger()+20000000);
                QVERIFY(w.primary->arrivalDetails->text().contains(QString("实验接收上限 %1 ms").arg(limit/1.e6,0,'f',3)));
                testedLate=true;break;
            }
            if(testedLate)break;
        }
        QVERIFY(testedLate);
        grace->setValue(39);
        w.openArchive(w.primary->archive->directory+"/result.json");
        QTRY_COMPARE_WITH_TIMEOUT(loaded.count(),2,60000);QCOMPARE(grace->value(),20);
        grace->setValue(40);
        QTest::mouseClick(w.findChild<QPushButton*>("start"),Qt::LeftButton);
        QTRY_COMPARE_WITH_TIMEOUT(loaded.count(),3,120000);
        auto second=readObject(w.primary->archive->launchScenario);
        QCOMPARE(second["receiver_wait"].toObject()["extra_ns"].toInteger(),40000000LL);
        QCOMPARE(second["media_manifest"].toObject()["sha256"],frozen["media_manifest"].toObject()["sha256"]);
        QCOMPARE(second["network"],frozen["network"]);
        QTemporaryDir precision(root+"/build/desktop-qt6/precision-XXXXXX");QVERIFY(precision.isValid());
        reference["receiver_wait"]=QJsonObject{{"mode","hold_to_deadline"},{"extra_ns",20500001}};
        QFile exact(precision.filePath("scenario.json"));QVERIFY(exact.open(QIODevice::WriteOnly));
        exact.write(QJsonDocument(reference).toJson());exact.close();w.setScenario(exact.fileName());
        QVERIFY(grace->text().contains("20.500001 ms"));
        QTest::mouseClick(w.findChild<QPushButton*>("start"),Qt::LeftButton);
        QTRY_COMPARE_WITH_TIMEOUT(loaded.count(),4,120000);
        QCOMPARE(readObject(w.primary->archive->launchScenario)["receiver_wait"].toObject()["extra_ns"].toInteger(),20500001LL);
        QVERIFY(grace->text().contains("20.500001 ms"));
        w.setScenario(root+"/configs/webrtc/scenario.json");QVERIFY(!waiting->isVisible());
        QCOMPARE(readObject(dir.filePath("scenario-mid280.json"))["network"].toObject()["background"].toObject()["mode"].toString(),QString("none"));
        QVERIFY(!extra->isVisible());
    }
    void frameTrendMetricsKeepGapsAndLateDelivery() {
        Archive archive;
        archive.frames = {
            QJsonObject{{"source_frame_id",21},{"frame_closed_ns",35'000'000},{"delivered_ns",35'000'000},
                        {"first_source_sent_ns",10'000'000},{"hard_deadline_ns",30'000'000},
                        {"source_bytes",75},{"total_source_bytes",100}},
            QJsonObject{{"source_frame_id",20},{"frame_closed_ns",30'000'000},{"delivered_ns",QJsonValue::Null},
                        {"source_bytes",0},{"total_source_bytes",100}},
            QJsonObject{{"source_frame_id",22},{"frame_closed_ns",40'000'000},{"delivered_ns",39'000'000},
                        {"source_bytes",50}}
        };
        const auto samples=frameMetricSamples(archive);
        QCOMPARE(samples.size(),3);
        QCOMPARE(samples[0].sourceId,20);
        QVERIFY(!samples[0].latencyMs && samples[0].completenessPct);
        QCOMPARE(*samples[0].completenessPct,0.);
        QCOMPARE(*samples[1].latencyMs,25.);
        QCOMPARE(*samples[1].completenessPct,75.);
        QVERIFY(samples[1].late);
        QVERIFY(!samples[2].latencyMs && !samples[2].completenessPct);
    }
    void actualCloudTransmissionTrends() {
        Workbench window(root,python);
        window.resize(1220,800);
        window.show();
        QSignalSpy loaded(&window,&Workbench::archiveOpened);
        window.setScenario(root+"/configs/vobree/continuous/scenario-mid280.json");
        QTest::mouseClick(window.findChild<QPushButton*>("start"),Qt::LeftButton);
        QTRY_COMPARE_WITH_TIMEOUT(loaded.count(),1,90000);
        const auto& archive=*window.primary->archive;
        auto *chart=window.primary->findChild<QWidget*>("frameTrends");
        QVERIFY(chart);
        auto *tabs=window.primary->findChild<QTabWidget*>();
        QCOMPARE(tabs->tabText(tabs->indexOf(chart)),QString("传输曲线"));
        tabs->setCurrentWidget(chart);
        QTRY_VERIFY(chart->isVisible());
        QVERIFY(!window.primary->timeline->isVisible());
        const auto frame=archive.frames.first();
        window.seek(0);
        chart->setFocus();
        QTest::keyClick(chart,Qt::Key_Right);
        QCOMPARE(window.cursor(),frame["frame_closed_ns"].toInteger());
        const auto latency=(frame["delivered_ns"].toInteger()-frame["first_source_sent_ns"].toInteger())/1.e6;
        const auto completeness=100.*frame["source_bytes"].toInteger()/frame["total_source_bytes"].toInteger();
        QVERIFY(chart->accessibleDescription().contains(QString::number(latency,'f',1)+" ms"));
        QVERIFY(chart->accessibleDescription().contains(QString::number(completeness,'f',1)+"%"));
        QTest::keyClick(chart,Qt::Key_Right);
        const auto second=archive.frames[1]["frame_closed_ns"].toInteger();
        QCOMPARE(window.cursor(),second);
        QTest::keyClick(chart,Qt::Key_Left);
        QCOMPARE(window.cursor(),frame["frame_closed_ns"].toInteger());
        const int x=qRound(58+(chart->width()-78)*double(second)/archive.endNs);
        QTest::mouseClick(chart,Qt::LeftButton,Qt::NoModifier,{x,chart->height()/3});
        QCOMPARE(window.cursor(),second);
        window.seek(archive.frames[8]["frame_closed_ns"].toInteger());
        QEvent leave(QEvent::Leave);
        QCoreApplication::sendEvent(chart,&leave);
        QCoreApplication::processEvents();
        QVERIFY(window.grab().save(root+"/build/desktop-qt6/qt-cloud-transmission-trends.png"));
        window.resize(1024,720);
        QCoreApplication::processEvents();
        QVERIFY(window.width()<=1024 && window.height()<=720);
    }
    void actualCloudPreview() {
        Workbench w(root,python);w.show();QSignalSpy loaded(&w,&Workbench::archiveOpened);
        w.setScenario(root+"/configs/vobree/scenario.json");
        auto *cost=w.findChild<QComboBox*>("waitCost");QVERIFY(cost && cost->isVisible());
        cost->setCurrentIndex(cost->findData(.0005));
        QTest::mouseClick(w.findChild<QPushButton*>("start"),Qt::LeftButton);
        QTRY_COMPARE_WITH_TIMEOUT(loaded.count(),1,90000);
        auto& run=*w.primary->archive;QVERIFY(run.cloud());QVERIFY(!run.frames.isEmpty());
        auto waiting=readObject(run.launchScenario)["receiver_wait"].toObject();
        QCOMPARE(waiting["mode"].toString(),QString("adaptive"));QCOMPARE(waiting["cost_per_ms"].toDouble(),.0005);
        QCOMPARE(cost->currentData().toDouble(),.0005);
        QFile nativeIni(run.directory+"/native/vo.ini");QVERIFY(nativeIni.open(QIODevice::ReadOnly));
        bool nativeCost=false;
        while(!nativeIni.atEnd()) {
            auto fields=nativeIni.readLine().split('=');
            if(fields.value(0).trimmed()!="*.receiver.app[0].waitCostPerMs")continue;
            QCOMPARE(fields.value(1).trimmed().toDouble(),.0005);nativeCost=true;break;
        }
        QVERIFY(nativeCost);
        const auto f=run.frames.first();
        w.seek(f["frame_closed_ns"].toInteger());
        auto s=w.primary->media->current();QCOMPARE(s.tx,f["tx_frame_id"].toInteger());
        QSet<qint64> ids;for(auto id:f["unit_ids"].toArray())ids.insert(id.toInteger());
        QVERIFY(!ids.isEmpty());QCOMPARE(s.units,ids);
        auto source=readObject(run.directory+"/media.json")["frames"].toArray().first().toObject();
        // Recompute packet endpoints directly from the persisted event stream, independently of Archive::load.
        QFile raw(run.directory+"/events.ndjson");QVERIFY(raw.open(QIODevice::ReadOnly));
        qint64 first=-1,lastBefore=-1,last=-1,post=0;bool closed=false;
        while(!raw.atEnd()){
            auto event=QJsonDocument::fromJson(raw.readLine()).object();
            if(event["tx_frame_id"].toInteger(-1)!=s.tx)continue;
            if(event["event_type"]=="frame_closed")closed=true;
            const auto role=event["details"].toObject()["role"].toString();
            if(event["event_type"]!="packet_received" || event["direction"]!="uplink" ||
               !QStringList{"metadata","source","repair","retransmission"}.contains(role))continue;
            last=event["sim_time_ns"].toInteger();
            if(first<0)first=last;
            if(closed)++post;else lastBefore=last;
        }
        auto evidence=run.arrivals.value(s.tx);
        QCOMPARE(evidence.first,first);QCOMPARE(evidence.last,last);
        QCOMPARE(evidence.beforeClose,lastBefore);QCOMPARE(evidence.afterCloseCount,post);
        auto details=w.primary->arrivalDetails->text();
        QVERIFY(details.contains(QString("收到首包 %1 ms").arg(first/1.e6,0,'f',3)));
        QVERIFY(details.contains(QString("末包至关闭 %1 ms").arg((f["frame_closed_ns"].toInteger()-lastBefore)/1.e6,0,'f',3)));
        QVERIFY(details.contains(QString("关闭后 %1 包").arg(post)));
        auto files=readObject(run.directory+"/result.json")["artifacts"].toObject();
        if(files.contains("wait_trace")) {
            QFile native(QDir(run.directory).filePath(files["wait_trace"].toObject()["path"].toString()));
            QVERIFY(native.open(QIODevice::ReadOnly));
            auto columns=native.readLine().trimmed().split(',');
            bool found=false;
            while(!native.atEnd()) {
                auto r=native.readLine().trimmed().split(',');
                if(r.value(columns.indexOf("tx_frame_id")).toLongLong()!=s.tx || r.value(columns.indexOf("event"))!="close")continue;
                found=true;const auto checks=r[columns.indexOf("checks")].toLongLong();
                const auto extensions=r[columns.indexOf("extensions")].toLongLong();
                QVERIFY(details.contains(QString("实际检查 %1 次 · 续等 %2 次").arg(checks).arg(extensions)));
                QCOMPARE(run.waitChecks.value(s.tx).extraBytes,r[columns.indexOf("extra_source_bytes")].toLongLong());
                break;
            }
            QVERIFY(found);
        } else QVERIFY(details.contains("未记录逐次软检查"));
        ArrivalEvidence sameTick;sameTick.receive(10,false);sameTick.receive(15,false);
        sameTick.receive(15,true);sameTick.receive(20,true);
        QCOMPARE(sameTick.beforeClose,15);QCOMPARE(sameTick.last,20);QCOMPARE(sameTick.afterCloseCount,2);
        const auto total=source["units"].toArray().size();
        const double ratio=100.0*f["source_bytes"].toInteger()/f["total_source_bytes"].toInteger();
        QVERIFY(w.primary->metrics->text().contains("各帧等权均值"));
        QVERIFY(w.primary->state->text().contains(QString::number(ratio,'f',2)+"%"));
        QVERIFY(w.primary->state->text().contains(QString("%1 / %2 组").arg(ids.size()).arg(total)));
        w.seek(f["generated_ns"].toInteger());
        QVERIFY(w.primary->state->text().contains("待交付"));
        w.seek(f["frame_closed_ns"].toInteger());
        QVERIFY(!run.points.value(s.source).isEmpty());
        QCoreApplication::processEvents();
        QTRY_VERIFY(w.primary->state->height()>=2*w.primary->state->fontMetrics().lineSpacing());
        QTRY_VERIFY(w.primary->metrics->height()>=3*w.primary->metrics->fontMetrics().lineSpacing());
        QVERIFY(w.grab().save(root+"/build/desktop-qt6/qt-cloud-recovery.png"));
    }
    void cancelRealWorker() {
        QTemporaryDir temp(root+"/build/desktop-qt6/cancel-XXXXXX");QVERIFY(temp.isValid());
        auto scenario=readObject(root+"/configs/webrtc/scenario.json");
        auto net=scenario["network"].toObject();net["background"]=QJsonObject{{"mode","constant"},{"offered_mbps",500},{"packet_bytes",100}};
        scenario["network"]=net;scenario["window"]=QJsonObject{{"start_ns",0},{"end_ns",5000000000LL},{"follow_up_ns",100000000}};
        QFile f(temp.filePath("scenario.json"));QVERIFY(f.open(QIODevice::WriteOnly));f.write(QJsonDocument(scenario).toJson());f.close();
        Workbench w(root,python);w.setScenario(f.fileName());QSignalSpy done(&w,&Workbench::workerEnded);
        w.start();w.cancel();QTRY_COMPARE_WITH_TIMEOUT(done.count(),1,90000);
        QCOMPARE(done.first().first().toString(),QString("cancelled"));
        QCOMPARE(readObject(root+"/runs/"+w.runId()+"/result.json")["status"].toString(),QString("cancelled"));
    }
};
QTEST_MAIN(DesktopCheck)
#include "test_workbench.moc"
