#include "workbench.h"
#include "scenarios.h"
#include "live_run_cases.h"
#include <QtTest>
#include <QFutureWatcher>

class DesktopCheck : public QObject {
    Q_OBJECT
    const QString root=QDir(qEnvironmentVariable("SIM_PROJECT_ROOT")).absolutePath();
    const QString python=qEnvironmentVariable("SIM_WORKBENCH_PYTHON","D:/AppData/miniconda3/envs/py311/python.exe");
private slots:
    void applicationIconIsLoaded() {
        // T06: use the packaged application mark even for an independently opened window.
        Workbench window(root,python);
        const QPixmap small=window.windowIcon().pixmap(16,16);
        QVERIFY(!small.isNull());
        QVERIFY(small.hasAlphaChannel());
        QCOMPARE(small.toImage().pixelColor(0,0).alpha(),0);
    }

    void backgroundTrafficStepperKeepsItsControls() {
        // T06: ability to edit and click at the minimum supported window size.
        Workbench window(root,python);
        window.resize(1024,720);
        window.setScenario(root+"/configs/vobree/environments/scenario-mid280.json");
        window.show();
        auto *spin=window.findChild<QDoubleSpinBox*>("extraBackground");
        QVERIFY(spin && spin->isVisible());
        auto *editor=spin->findChild<QLineEdit*>();
        QVERIFY(editor);
        QStyleOptionSpinBox option;
        option.initFrom(spin);
        option.subControls=QStyle::SC_All;
        const auto plus=spin->style()->subControlRect(QStyle::CC_SpinBox,&option,QStyle::SC_SpinBoxUp,spin);
        const auto minus=spin->style()->subControlRect(QStyle::CC_SpinBox,&option,QStyle::SC_SpinBoxDown,spin);
        const auto edit=spin->style()->subControlRect(QStyle::CC_SpinBox,&option,QStyle::SC_SpinBoxEditField,spin);
        QVERIFY(plus.width()>=22 && plus.height()>=20);
        QCOMPARE(minus.right()+1,plus.left());
        QCOMPARE(plus.center().y(),minus.center().y());
        QVERIFY(edit.right()<minus.left());
        QVERIFY(spin->rect().contains(plus) && spin->rect().contains(minus));
        QTest::mouseClick(spin,Qt::LeftButton,Qt::NoModifier,minus.center());
        QCOMPARE(spin->value(),0.);
        QTest::mouseClick(spin,Qt::LeftButton,Qt::NoModifier,plus.center());
        QCOMPARE(spin->value(),10.);
        QTest::keyClick(spin,Qt::Key_Up);
        QCOMPARE(spin->value(),20.);
        QTest::mouseClick(spin,Qt::LeftButton,Qt::NoModifier,minus.center());
        QCOMPARE(spin->value(),10.);
        editor->selectAll();
        QTest::keyClicks(editor,"12.5");
        QTest::keyClick(editor,Qt::Key_Return);
        QCOMPARE(spin->value(),12.5);
        QCOMPARE(spin->suffix(),QString(" Mbps"));
        QVERIFY(window.width()<=1024 && window.height()<=720);
        QVERIFY(spin->grab().save(root+"/build/desktop-app-icon/background-stepper.png"));
    }

    void compactProfileAndDetails() {
        // R01/T06: the run setup remains readable at the minimum supported size.
        Workbench window(root,python);
        window.resize(1024,720);
        window.show();
        window.setScenario(root+"/configs/vobree/environments/scenario-mid280.json");
        auto *summary=window.findChild<QLabel*>("profileInfo");
        auto *button=window.findChild<QPushButton*>("profileDetailsButton");
        auto *dialog=window.findChild<QDialog*>("profileDetailsDialog");
        auto *details=window.findChild<QPlainTextEdit*>("profileDetailsText");
        auto *route=window.findChild<QWidget*>("profileRoute");
        QVERIFY(summary && button && dialog && details && route);
        QVERIFY(button->isVisible());
        QVERIFY(!summary->wordWrap());
        QVERIFY(!summary->text().contains('\n'));
        QVERIFY(summary->text().contains("Octree"));
        QVERIFY(summary->text().contains("帧"));
        QVERIFY(!summary->text().contains("基础传播"));
        QCOMPARE(route->accessibleName(),QString("点云上行，从采集端经 R1、R2 到云端"));
        QVERIFY(!dialog->isVisible());
        button->setFocus();
        QTest::keyClick(button,Qt::Key_Space);
        QTRY_VERIFY(dialog->isVisible());
        QVERIFY(details->isReadOnly());
        QVERIFY(details->toPlainText().contains("基础传播 RTT"));
        QVERIFY(details->toPlainText().contains("丢包 IID 3%"));
        QVERIFY(dialog->grab().save(root+"/build/desktop-qt6/qt-cupertino-profile-details.png"));
        QTest::keyClick(dialog,Qt::Key_Escape);
        QTRY_VERIFY(!dialog->isVisible());
        QVERIFY(window.width()<=1024 && window.height()<=720);
        QVERIFY(window.grab().save(root+"/build/desktop-qt6/qt-cupertino-compact-setup.png"));
        window.setScenario(root+"/configs/webrtc/scenario-measured-h264.json");
        QCOMPARE(route->accessibleName(),QString("视频下行，从云端经 R2、R1 到头显"));
        QCoreApplication::processEvents();
        QVERIFY(window.width()<=1024 && window.height()<=720);
        QVERIFY(window.grab().save(root+"/build/desktop-qt6/qt-cupertino-compact-vr.png"));
    }

    void builtInMediaOnlyContainsLongSequences() {
        QTemporaryDir fixture(root+"/build/cloud-budget-menu-XXXXXX");
        QVERIFY(fixture.isValid());
        QDir folder(fixture.path());
        QVERIFY(folder.mkpath("configs/vobree/environments"));
        QVERIFY(QFile::copy(root+"/configs/vobree/environments/catalog.json",
                            folder.filePath("configs/vobree/environments/catalog.json")));
        const auto source=root+"/configs/vobree/continuous/scenario-mid280.json";
        for(const auto& name : {"long-vobree-budget120", "long-vobree-budget135", "long-vobree-budget150",
                                 "long-vobree-budget150-adaptive"}) {
            const auto preset=QString("build/%1").arg(name);
            QVERIFY(folder.mkpath(preset));
            QVERIFY(QFile::copy(source,folder.filePath(preset+"/scenario-mid280.json")));
        }
        QVERIFY(folder.mkpath("build/long-vobree-demo"));
        QVERIFY(QFile::copy(source,folder.filePath("build/long-vobree-demo/scenario-step400.json")));
        for(const auto& dir : {"sequence-300x1", "sequence-300x4"}) {
            const auto preset=QString("build/longdress-dataset/%1").arg(dir);
            QVERIFY(folder.mkpath(preset));
            QVERIFY(QFile::copy(source,folder.filePath(preset+"/scenario.json")));
        }

        QVERIFY(folder.mkpath("configs/webrtc"));
        const auto stereo=root+"/configs/webrtc/scenario-head-motion-h265.json";
        for (const auto& name : {"scenario-measured-h264.json", "scenario-head-motion-h264.json",
                                 "scenario-head-motion-h265.json"}) {
            QVERIFY(QFile::copy(stereo,folder.filePath(QString("configs/webrtc/%1").arg(name))));
        }
        QVERIFY(scenarioChoices(fixture.path(),"webrtc_stereo_downlink").isEmpty());
        QVERIFY(folder.mkpath("build/stereo-long"));
        QVERIFY(QFile::copy(stereo,folder.filePath("build/stereo-long/scenario.json")));

        const auto cloudChoices=scenarioChoices(fixture.path(),"vobree_uplink");
        QCOMPARE(cloudChoices.size(),1);
        QVERIFY(cloudChoices.first().path.endsWith("/sequence-300x4/scenario.json"));
        const auto stereoChoices=scenarioChoices(fixture.path(),"webrtc_stereo_downlink");
        QCOMPARE(stereoChoices.size(),1);
        QVERIFY(stereoChoices.first().path.endsWith("/stereo-long/scenario.json"));
    }
    void preparedLongPresetsFillTheSetupCard() {
        if(scenarioChoices(root,"vobree_uplink").isEmpty() || scenarioChoices(root,"webrtc_stereo_downlink").isEmpty())
            QSKIP("Both long media inputs must be prepared to record the actual setup cards");
        Workbench window(root,python);
        window.resize(1220,800);
        window.show();
        auto *business=window.findChild<QComboBox*>("businessChoice");
        auto *source=window.findChild<QComboBox*>("scenarioChoice");
        auto *summary=window.findChild<QLabel*>("profileInfo");
        auto *waiting=window.findChild<QComboBox*>("waitMode");
        auto *card=window.findChild<QFrame*>("settingsCard");
        QVERIFY(business && source && summary && waiting && card);
        QCOMPARE(source->count(),1);
        QCOMPARE(summary->text(),QString("Octree · 1200 帧"));
        QCOMPARE(waiting->currentData().toString(),QString("adaptive_probe"));
        QCoreApplication::processEvents();
        QVERIFY(card->grab().save(root+"/build/desktop-qt6/qt-cupertino-longdress-card.png"));

        business->setCurrentIndex(business->findData("webrtc_stereo_downlink"));
        QCOMPARE(source->count(),1);
        QCOMPARE(summary->text(),QString("H.265 3840 × 2160 · 2400 帧"));
        QCoreApplication::processEvents();
        QVERIFY(card->grab().save(root+"/build/desktop-qt6/qt-cupertino-stereo-card.png"));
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
        window.setScenario(root+"/configs/webrtc/scenario-head-motion-h265.json");
        QVERIFY(source->currentData().toString().endsWith("/scenario-head-motion-h265.json"));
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
        const auto hevcPath=root+"/configs/webrtc/scenario-measured-h265.json";
        window.setScenario(hevcPath);
        window.setScenario(root+"/configs/webrtc/scenario-measured-h264.json");
        QVERIFY(source->currentData().toString().endsWith("/scenario-measured-h264.json"));
        auto *info=window.findChild<QPlainTextEdit*>("profileDetailsText");
        QVERIFY(info);
        const auto original=source->currentData();
        network->setCurrentIndex(network->findData("step400"));
        QCOMPARE(source->currentData(),original);
        QVERIFY(info->toPlainText().contains("下行"));
        QVERIFY(info->toPlainText().contains("轨迹阶跃"));
        auto *offset=window.findChild<QComboBox*>("pathOffset");
        QVERIFY(offset && offset->isVisible());
        QCOMPARE(offset->count(),3);offset->setCurrentIndex(1);
        QCOMPARE(offset->currentData().toLongLong(),49800LL);
        QVERIFY(info->toPlainText().contains("轨迹起点 49800 ms"));
        const int hevc=source->findData(hevcPath);
        QVERIFY(hevc>=0);
        source->setCurrentIndex(hevc);
        QCOMPARE(network->currentData().toString(),QString("step400"));
        QCOMPARE(offset->currentData().toLongLong(),49800LL);
        QVERIFY(info->toPlainText().contains("H.265"));
        business->setCurrentIndex(business->findData("vobree_uplink"));
        QCOMPARE(network->currentData().toString(),QString("step400"));
        QCOMPARE(offset->currentData().toLongLong(),49800LL);
        business->setCurrentIndex(business->findData("webrtc_stereo_downlink"));
        QCOMPARE(network->currentData().toString(),QString("step400"));
        QCOMPARE(offset->currentData().toLongLong(),49800LL);
        window.setScenario(original.toString());
        window.setScenario(hevcPath);
        network->setCurrentIndex(network->findData("step400"));
        offset->setCurrentIndex(1);
        QCOMPARE(network->currentData().toString(),QString("step400"));
        QCOMPARE(offset->currentData().toLongLong(),49800LL);
        QVERIFY(info->toPlainText().contains("H.265"));
        QVERIFY(info->toPlainText().contains("3840 × 2160"));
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
        // Run again without touching controls: keep the frozen inputs, clear the previous view.
        window.start();
        QVERIFY(!window.primary->archive);
        QTRY_COMPARE_WITH_TIMEOUT(loaded.count(),2,120000);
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
        window.setScenario(original.toString());
        network->setCurrentIndex(network->findData("step400"));
        offset->setCurrentIndex(1);
        window.openArchive(hevcArchive);QTRY_COMPARE_WITH_TIMEOUT(loaded.count(),4,120000);
        QCOMPARE(network->currentIndex(),0);
        source->setCurrentIndex(source->findData(original));
        QCOMPARE(network->currentIndex(),0);
    }
    void switchingBusinessClearsCompletedResults() {
        // R06/T06: exercise point-cloud completion, manual switching, then stereo completion.
        Workbench window(root,python);
        window.setScenario(root+"/configs/vobree/environments/scenario-mid280.json");
        window.findChild<QCheckBox*>("liveEnabled")->setChecked(false);
        window.show();
        QSignalSpy loaded(&window,&Workbench::archiveOpened);
        window.start();
        QTRY_COMPARE_WITH_TIMEOUT(loaded.count(),1,90000);
        QVERIFY(window.primary->archive->cloud());
        const auto first=window.primary->archive->directory+"/result.json";
        window.openArchive(first,true);
        QTRY_COMPARE_WITH_TIMEOUT(loaded.count(),2,90000);
        QVERIFY(window.secondary->archive.has_value());
        window.seek(window.primary->archive->frames.last()["frame_closed_ns"].toInteger());
        QVERIFY(window.primary->media->current().source>=0);
        QVERIFY(window.primary->trends->accessibleDescription().contains("帧时延"));
        QVERIFY(window.primary->frameTable->rowCount()>0);
        QVERIFY(!window.primary->metrics->text().isEmpty());
        auto *business=window.findChild<QComboBox*>("businessChoice");
        QVERIFY(business);
        business->setCurrentIndex(business->findData("webrtc_stereo_downlink"));
        QVERIFY(!window.primary->archive && !window.secondary->archive);
        QVERIFY(window.secondary->isHidden());
        QCOMPARE(window.cursor(),0);
        for(auto *panel:{window.primary,window.secondary}){
            QCOMPARE(panel->media->current().source,-1);
            QCOMPARE(panel->trends->durationNs(),0);
            QVERIFY(!panel->timeline->archive);
            QVERIFY(panel->metrics->text().isEmpty());
            QVERIFY(panel->source->text().isEmpty());
            QVERIFY(panel->configuration->toPlainText().isEmpty());
            QVERIFY(panel->arrivalDetails->text().isEmpty());
            QCOMPARE(panel->queueTable->rowCount(),0);
            QCOMPARE(panel->frameTable->rowCount(),0);
        }
        QVERIFY(!window.findChild<QSlider*>()->isEnabled());
        QVERIFY(!window.findChild<QPushButton*>("play")->isEnabled());
        QVERIFY(QFileInfo::exists(first));
        window.setScenario(root+"/configs/webrtc/scenario-measured-h265.json");
        window.start();
        QVERIFY(!window.primary->archive);
        QTRY_COMPARE_WITH_TIMEOUT(loaded.count(),3,90000);
        QCOMPARE(window.primary->archive->business,QString("webrtc_stereo_downlink"));
        QVERIFY(!window.primary->archive->eyes.isEmpty());
        QVERIFY(window.findChild<QPushButton*>("play")->isEnabled());
    }
    void switchingDuringArchiveVerificationKeepsNewBusiness() {
        // R06/T06: completion schedules archive verification before releasing the next selection.
        Workbench window(root,python);
        window.setScenario(root+"/configs/webrtc/scenario.json");
        window.findChild<QCheckBox*>("liveEnabled")->setChecked(false);
        auto *business=window.findChild<QComboBox*>("businessChoice");
        QVERIFY(business);
        QSignalSpy loaded(&window,&Workbench::archiveOpened);
        QPointer<QProcess> verifier;
        bool switched=false;
        connect(&window,&Workbench::workerEnded,&window,[&](const QString& status){
            if(status!="completed")return;
            for(auto *process:window.findChildren<QProcess*>()){
                if(process->arguments().value(2)=="verify")verifier=process;
            }
            switched=!verifier.isNull();
            business->setCurrentIndex(business->findData("vobree_uplink"));
        });
        window.start();
        QTRY_VERIFY_WITH_TIMEOUT(switched,45000);
        QTRY_VERIFY_WITH_TIMEOUT(verifier.isNull(),45000);
        QTRY_VERIFY_WITH_TIMEOUT(window.findChildren<QFutureWatcherBase*>().isEmpty(),45000);
        QCOMPARE(business->currentData().toString(),QString("vobree_uplink"));
        QVERIFY(!window.primary->archive);
        QCOMPARE(loaded.count(),0);
        QCOMPARE(readObject(root+"/runs/"+window.runId()+"/result.json")["status"].toString(),QString("completed"));
    }
    void startsPointCloudWhileStereoArchiveIsBeingWritten_data() {
        QTest::addColumn<bool>("watchLive");
        QTest::addColumn<bool>("closeAfterStart");
        QTest::newRow("live")<<true<<false;
        QTest::newRow("batch")<<false<<false;
        QTest::newRow("close_while_saving")<<true<<true;
    }
    void startsPointCloudWhileStereoArchiveIsBeingWritten() {
        // R06/T06: use a real stereo run and start real point-cloud transport during archive writing.
        QFETCH(bool,watchLive);
        QFETCH(bool,closeAfterStart);
        Workbench window(root,python);
        window.setScenario(root+"/configs/webrtc/scenario-head-motion-h265.json");
        window.findChild<QCheckBox*>("liveEnabled")->setChecked(watchLive);
        window.show();
        auto *start=window.findChild<QPushButton*>("start");
        QVERIFY(start && start->isEnabled());
        QSignalSpy loaded(&window,&Workbench::archiveOpened);
        QTest::mouseClick(start,Qt::LeftButton);
        QVERIFY(!start->isEnabled());
        const auto stereoId=window.runId();
        const auto stereoPath=root+"/runs/"+stereoId;
        const auto statusFile=stereoPath+"/status.json";
        QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(statusFile),10000);
        QTRY_COMPARE_WITH_TIMEOUT(readObject(statusFile)["phase"].toString(),QString("archiving"),60000);
        QVERIFY(!QFileInfo::exists(stereoPath+"/result.json"));

        window.setScenario(root+"/configs/vobree/environments/scenario-mid280.json");
        QTRY_VERIFY_WITH_TIMEOUT(start->isEnabled(),1000);
        const bool canStart=start->isEnabled() && !QFileInfo::exists(stereoPath+"/result.json");
        if(canStart)QTest::mouseClick(start,Qt::LeftButton);
        const auto cloudId=window.runId();
        QVERIFY2(canStart && cloudId!=stereoId,"Archive writing still monopolizes the run button after selecting point cloud");
        QSignalSpy shutdown(&window,&Workbench::shutdownReady);
        if(closeAfterStart){
            QVERIFY(window.close());
            QVERIFY(window.isHidden());
            QTRY_COMPARE_WITH_TIMEOUT(shutdown.count(),1,90000);
            const auto cloudIndex=readObject(root+"/runs/"+cloudId+"/result.json");
            QCOMPARE(cloudIndex["status"].toString(),QString("cancelled"));
        }else{
            QTRY_COMPARE_WITH_TIMEOUT(loaded.count(),1,90000);
            QCOMPARE(window.primary->archive->id,cloudId);
            QVERIFY(window.primary->archive->cloud());
        }
        QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(stereoPath+"/result.json"),90000);
        QCOMPARE(readObject(stereoPath+"/result.json")["status"].toString(),QString("completed"));
        QVERIFY(!QFileInfo::exists(stereoPath+"/cancel.request"));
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

        w.primary->tabs->setCurrentWidget(w.primary->trends->parentWidget());
        QCOMPARE(w.secondary->tabs->currentWidget(),w.secondary->trends->parentWidget());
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
            const auto text=w.findChild<QPlainTextEdit*>("profileDetailsText")->toPlainText();
            return text.contains(codec) && text.contains(speed);
        };
        w.setScenario(ordinaryPath);
        QVERIFY(hasProfile("H.264","50 Mbps"));
        w.openArchive(originalDir+"/result.json");
        QTRY_COMPARE_WITH_TIMEOUT(loaded.count(),2,60000);
        QVERIFY(hasProfile("H.265","43 Mbps"));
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
        w.setScenario(ordinaryPath);w.setScenario(frozen);QVERIFY(hasProfile("H.265","43 Mbps"));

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
        QVERIFY(hasProfile("H.265","43 Mbps"));
    }
    void paperProfilesAndBackgroundOverride() {
        Workbench w(root,python);w.show();
        w.setScenario(root+"/configs/vobree/environments/scenario-mid280.json");
        auto *menu=w.findChild<QComboBox*>("scenarioChoice");
        auto *profile=w.findChild<QPlainTextEdit*>("profileDetailsText");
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
        QCOMPARE(menu->findData(QFileInfo(root+"/configs/vobree/continuous/scenario-mid280.json").absoluteFilePath()),-1);
        QVERIFY(menu->currentData().toString().endsWith("environments/scenario-mid280.json"));
        QVERIFY(profile->toPlainText().contains("额外背景 关闭"));QVERIFY(profile->toPlainText().contains("IID 3%"));
        QVERIFY(profile->toPlainText().contains("乱序 0.4%"));QVERIFY(profile->toPlainText().contains("基础传播 RTT"));
        auto reference=readObject(menu->currentData().toString());
        auto end=reference["window"].toObject()["end_ns"].toInteger();
        QVERIFY(profile->toPlainText().contains(QString("观测 [0, %1) ms").arg(end/1.e6)));QCOMPARE(extra->value(),0.);
        w.setScenario(QFileInfo(dir.filePath("scenario-step400.json")).absoluteFilePath());
        QVERIFY(profile->toPlainText().contains("轨迹阶跃"));
        w.setScenario(QFileInfo(dir.filePath("scenario-burst320.json")).absoluteFilePath());
        QVERIFY(profile->toPlainText().contains("GE4"));
        w.setScenario(QFileInfo(dir.filePath("scenario-mid280.json")).absoluteFilePath());
        waiting->setCurrentIndex(waiting->findData("hold_to_deadline"));grace->setValue(20);
        extra->setValue(12.5);QVERIFY(profile->toPlainText().contains("额外背景竞争压力测试"));QVERIFY(profile->toPlainText().contains("12.5 Mbps"));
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
    void networkActivityWaitsForCompleteWindows() {
        QTemporaryDir directory(root+"/build/network-journal-XXXXXX");
        QVERIFY(directory.isValid());
        const auto path=directory.filePath("network.ndjson");
        NetworkActivity activity;
        QVERIFY(!activity.read(path,"sample",200'000'000,true));
        QFile stream(path);
        QVERIFY(stream.open(QIODevice::WriteOnly));
        const QByteArray first(R"({"version":1,"run_id":"sample","start_ns":0,"end_ns":100000000,"uplink":[[1500,0,0,0,0],[0,0,0,0,0],[0,0,0,0,0]],"downlink":[[0,0,0,0,0],[0,0,0,0,0],[0,0,0,0,0]],"background":false})");
        QCOMPARE(stream.write(first),first.size());
        QVERIFY(stream.flush());
        QVERIFY(!activity.read(path,"sample",200'000'000,true));
        QCOMPARE(stream.write("\n"),1);
        QVERIFY(stream.flush());
        QVERIFY(activity.read(path,"sample",200'000'000,true));
        QVERIFY(!activity.at(99'999'999));
        QVERIFY(activity.at(100'000'000));
        QCOMPARE(activity.at(100'000'000)->uplink[0].txBytes,1500);
        QCOMPARE(activity.at(100'000'000)->uplink[0].receiveErrors,0);
        QVERIFY(stream.write("{}\n")>0);
        QVERIFY(stream.flush());
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, activity.read(path,"sample",200'000'000,true));
    }

    void liveRunPreservesPartialLinesAndReceiverOrder() { checkLiveRunSplitLineAndOrder(); }
    void liveRunStereoUsesReceiverDisplaySlots() { checkLiveRunStereoDisplay(); }
    void actualLiveMediaAndTrends_data() {
        QTest::addColumn<QString>("scenario");
        QTest::addColumn<bool>("cloud");
        QTest::newRow("vobree") << QString("configs/vobree/continuous/scenario-mid280.json") << true;
        QTest::newRow("stereo") << QString("configs/webrtc/scenario-head-motion-h265.json") << false;
    }
    void actualLiveMediaAndTrends() {
        // R05/R07, T05/T07: media and chart evidence must predate archival.
        QFETCH(QString, scenario);
        QFETCH(bool, cloud);
        Workbench window(root,python);
        window.resize(1220,800);
        window.setScenario(QDir(root).filePath(scenario));
        window.show();
        auto *monitor=window.findChild<QWidget*>("liveMonitor");
        QVERIFY(monitor);
        auto *media=dynamic_cast<MediaView*>(monitor->findChild<QWidget*>("liveMedia"));
        auto *chart=dynamic_cast<FrameTrendView*>(monitor->findChild<QWidget*>("liveTrends"));
        auto *network=monitor->findChild<QWidget*>("liveNetwork");
        QVERIFY(media && chart && network);
        QSignalSpy loaded(&window,&Workbench::archiveOpened);
        QSignalSpy ended(&window,&Workbench::workerEnded);

        QDir rootDir(root);
        QVERIFY(rootDir.mkpath("build/desktop-live-evidence"));
        const QString screenshot=rootDir.filePath(QString("build/desktop-live-evidence/live-%1.png")
                                                   .arg(QString::fromLatin1(QTest::currentDataTag())));
        struct LiveWitness {
            qint64 timeNs;
            int closedFrames;
            DisplayState display;
            QString trend;
            bool beforeNativeEnd;
            bool clockAligned;
        };
        std::optional<LiveWitness> witness;
        bool screenshotSaved=false;
        connect(&window,&Workbench::liveFrameUpdated,&window,[&](qint64 timeNs,int closedFrames) {
            if((screenshotSaved && witness && witness->beforeNativeEnd) || loaded.count() || ended.count() || !closedFrames ||
               !monitor->isVisible() || !media->isVisible() || !chart->isVisible())return;
            const DisplayState displayed=media->current();
            if(displayed.tx<0 || displayed.source<0 || (cloud && displayed.units.isEmpty()))return;
            const QString trend=chart->accessibleDescription();
            if(!trend.contains("帧时延") || trend.contains("帧时延 —") || !trend.contains("%") ||
               timeNs<100'000'000)return;
            QFile stdoutLog(rootDir.filePath("runs/"+window.runId()+"/stdout.txt"));
            const bool simulationActive=stdoutLog.open(QIODevice::ReadOnly) &&
                !stdoutLog.readAll().contains("\nEnd.");
            if(!witness || (!witness->beforeNativeEnd && simulationActive))
                witness=LiveWitness{timeNs,closedFrames,displayed,trend,simulationActive,
                    network->isVisible() && network->accessibleDescription().contains(
                        cloud?"采集端 → R1 → R2 → 云端":"云端 → R2 → R1 → 头显") &&
                    network->accessibleDescription().contains(QString("–%1 ms").arg((timeNs/100'000'000)*100.,0,'f',3))};
            if(!screenshotSaved && simulationActive && closedFrames>=6)
                screenshotSaved=window.grab().save(screenshot);
        });

        window.start();
        QTRY_COMPARE_WITH_TIMEOUT(loaded.count(),1,120000);
        QVERIFY2(witness.has_value(),"No rendered frame and measured curve arrived before archive opening");
        QVERIFY2(witness->beforeNativeEnd,"Live media and curves appeared after OMNeT++ exited");
        QVERIFY(screenshotSaved);
        QVERIFY(window.primary->archive.has_value());
        QVERIFY(!monitor->isVisible());
        const Archive& archive=*window.primary->archive;
        QVERIFY(witness->closedFrames<archive.frames.size());
        QVERIFY(witness->clockAligned);
        QVERIFY(!archive.networkActivity.windows().isEmpty());
        const auto *sample=archive.networkActivity.at(witness->timeNs);
        QVERIFY(sample && sample->endNs<=witness->timeNs);
        const auto artifacts=readObject(archive.directory+"/result.json")["artifacts"].toObject();
        QVERIFY(artifacts.contains("network_activity"));
        QVERIFY(!artifacts.contains("vectors") && !artifacts.contains("link_frames") && !artifacts.contains("network_queue"));
        QCOMPARE(readObject(archive.directory+"/result.json")["recording_profile"].toString(),QString("compact"));
        QVERIFY(!QFile::exists(archive.directory+"/native/ppp-frames.csv"));
        QVERIFY(!QFile::exists(archive.directory+"/native/core-queue.csv"));
        QVERIFY(!QFile::exists(archive.directory+"/native/native.vec"));
        if(cloud) {
            const auto frame=std::find_if(archive.frames.cbegin(),archive.frames.cend(),[&](const auto& row) {
                return row["tx_frame_id"].toInteger(-1)==witness->display.tx;
            });
            QVERIFY(frame!=archive.frames.cend());
            QCOMPARE(witness->display.source,(*frame)["source_frame_id"].toInteger(-1));
            QSet<qint64> groups;
            for(const auto& group:(*frame)["unit_ids"].toArray())groups.insert(group.toInteger());
            QVERIFY(!groups.isEmpty());
            QCOMPARE(witness->display.units,groups);
            QVERIFY(!archive.points.value(witness->display.source).isEmpty());
        }else {
            const auto display=archive.at(witness->timeNs);
            QCOMPARE(witness->display.tx,display.tx);
            QCOMPARE(witness->display.source,display.source);
            QCOMPARE(witness->display.outcome,display.outcome);
            const auto paths=archive.eyes.value(display.source);
            const QImage left(paths.first),right(paths.second);
            QVERIFY(!left.isNull() && !right.isNull());
            QCOMPARE(left.size(),right.size());
            QVERIFY(left!=right);
        }
        const auto samples=frameMetricSamples(archive);
        const bool matches=std::any_of(samples.cbegin(),samples.cend(),[&](const FrameMetricSample& sample) {
            if(!sample.latencyMs || !sample.completenessPct || sample.timeNs>witness->timeNs)return false;
            return witness->trend.contains(QString("源帧 %1，关闭时刻 %2 ms")
                                           .arg(sample.sourceId).arg(sample.timeNs/1.e6,0,'f',1)) &&
                   witness->trend.contains(QString("帧时延 %1 ms").arg(*sample.latencyMs,0,'f',1)) &&
                   witness->trend.contains(QString("交付完整度 %1%").arg(*sample.completenessPct,0,'f',1));
        });
        QVERIFY2(matches,qPrintable(witness->trend));
    }
    void actualCloudTransmissionTrends() {
        Workbench window(root,python);
        window.resize(1220,800);
        window.show();
        QSignalSpy loaded(&window,&Workbench::archiveOpened);
        window.setScenario(root+"/configs/vobree/continuous/scenario-mid280.json");
        auto *waiting=window.findChild<QComboBox*>("waitMode");
        auto *cost=window.findChild<QComboBox*>("waitCost");
        QVERIFY(waiting && cost);
        const auto adaptiveLow=waiting->findData("adaptive_low");
        QVERIFY(adaptiveLow>=0);
        waiting->setCurrentIndex(adaptiveLow);
        cost->setCurrentIndex(cost->findData(.00075));
        QTest::mouseClick(window.findChild<QPushButton*>("start"),Qt::LeftButton);
        QTRY_COMPARE_WITH_TIMEOUT(loaded.count(),1,90000);
        const auto& archive=*window.primary->archive;
        const auto receiver=readObject(archive.launchScenario)["receiver_wait"].toObject();
        QCOMPARE(receiver["mode"].toString(),QString("adaptive_low"));
        QCOMPARE(receiver["cost_per_ms"].toDouble(),.00075);
        QCOMPARE(receiver["extra_ns"].toInteger(),0);
        auto *chart=window.primary->findChild<QWidget*>("frameTrends");
        QVERIFY(chart);
        auto *tabs=window.primary->findChild<QTabWidget*>();
        QCOMPARE(tabs->tabText(tabs->indexOf(chart->parentWidget())),QString("传输曲线"));
        tabs->setCurrentWidget(chart->parentWidget());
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
    void probeWaitLaunchKeepsScenarioDeadline() {
        // R02/R06, T02/T06: switch a legacy scene through the real Qt/CLI launch path.
        auto scenario=readObject(root+"/configs/vobree/environments/scenario-mid280.json");
        scenario["receiver_wait"]=QJsonObject{{"mode","adaptive_low"},{"extra_ns",0},{"min_collection_ns",120000000}};
        QTemporaryDir inputs(root+"/build/desktop-probe-XXXXXX");
        QVERIFY(inputs.isValid());
        QFile configuration(inputs.filePath("scenario.json"));
        QVERIFY(configuration.open(QIODevice::WriteOnly));
        QVERIFY(configuration.write(QJsonDocument(scenario).toJson())>0);
        configuration.close();

        Workbench window(root,python);
        window.show();
        window.setScenario(configuration.fileName());
        auto *waiting=window.findChild<QComboBox*>("waitMode");
        auto *cost=window.findChild<QComboBox*>("waitCost");
        auto *grace=window.findChild<QSpinBox*>("receiveGrace");
        QVERIFY(waiting && cost && grace);
        QCOMPARE(waiting->currentData().toString(),QString("adaptive_low"));
        const auto probe=waiting->findData("adaptive_probe");
        QVERIFY(probe>=0);
        waiting->setCurrentIndex(probe);
        QCOMPARE(waiting->currentText(),QString("自适应探测"));
        QVERIFY(cost->isVisible() && !grace->isVisible());
        cost->setCurrentIndex(cost->findData(.00075));
        window.findChild<QCheckBox*>("liveEnabled")->setChecked(false);

        QSignalSpy loaded(&window,&Workbench::archiveOpened);
        window.start();
        QTRY_COMPARE_WITH_TIMEOUT(loaded.count(),1,60000);
        const auto receiver=readObject(window.primary->archive->launchScenario)["receiver_wait"].toObject();
        QCOMPARE(receiver["mode"].toString(),QString("adaptive_probe"));
        QCOMPARE(receiver["extra_ns"].toInteger(),0);
        QCOMPARE(receiver["cost_per_ms"].toDouble(),.00075);
        QVERIFY(!receiver.contains("min_collection_ns"));
        QCOMPARE(waiting->currentData().toString(),QString("adaptive_probe"));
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
        // The compact profile stores the same packet endpoints as per-frame evidence.
        const auto arrival=f["arrivals"].toObject();
        QVERIFY(!arrival.isEmpty());
        const auto first=arrival["first_ns"].toInteger(-1);
        const auto lastBefore=arrival["before_close_ns"].toInteger(-1);
        const auto last=arrival["last_ns"].toInteger(-1);
        const auto post=arrival["after_close_count"].toInteger();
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
    void archivePickerClosesIndependently() {
        // R06/T06: the archive chooser must return control to the main event loop.
        Workbench window(root,python);
        window.show();
        QPushButton *open=nullptr;
        for(auto *button:window.findChildren<QPushButton*>())
            if(button->text()=="打开归档")open=button;
        QVERIFY(open);
        QSignalSpy archiveOpened(&window,&Workbench::archiveOpened);
        bool checked=false, accepted=false;
        QTimer::singleShot(0,&window,[&]{
            if(auto *picker=window.findChild<QFileDialog*>();picker && picker->isVisible())
                accepted=picker->close();
            checked=true;
        });
        open->click();
        QVERIFY2(!checked,"The chooser entered a nested dialog event loop");
        QTRY_VERIFY(checked);
        QVERIFY(accepted);
        QTRY_VERIFY(window.findChild<QFileDialog*>()==nullptr);
        QVERIFY(window.isVisible());
        QCOMPARE(archiveOpened.count(),0);
    }
    void windowCloseHidesWhileWorkerCancels_data() {
        QTest::addColumn<bool>("duringRun");
        QTest::newRow("starting")<<false;
        QTest::newRow("running")<<true;
    }
    void windowCloseHidesWhileWorkerCancels() {
        // R06/T06: the window closes at once, while the real runner journals the cancellation.
        QFETCH(bool,duringRun);
        Workbench window(root,python);
        window.setScenario(root+"/configs/webrtc/scenario-head-motion-h265.json");
        window.show();
        QSignalSpy done(&window,&Workbench::workerEnded);
        QSignalSpy shutdown(&window,&Workbench::shutdownReady);
        window.start();
        if(duringRun){
            const auto statusFile=root+"/runs/"+window.runId()+"/status.json";
            QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(statusFile),5000);
            QTRY_COMPARE_WITH_TIMEOUT(readObject(statusFile)["state"].toString(),QString("running"),15000);
        }
        const bool accepted=window.close();
        const bool hidden=window.isHidden();
        QTRY_COMPARE_WITH_TIMEOUT(done.count(),1,30000);
        QVERIFY2(accepted && hidden,"Closing still waits for the worker to end before dismissing the window");
        QCOMPARE(shutdown.count(),1);
        QCOMPARE(done.first().first().toString(),QString("cancelled"));
        QCOMPARE(readObject(root+"/runs/"+window.runId()+"/result.json")["status"].toString(),QString("cancelled"));
    }
    void cancelRealWorker() {
        QTemporaryDir temp(root+"/build/desktop-qt6/cancel-XXXXXX");QVERIFY(temp.isValid());
        auto scenario=readObject(root+"/configs/webrtc/scenario.json");
        auto net=scenario["network"].toObject();net["background"]=QJsonObject{{"mode","constant"},{"offered_mbps",500},{"packet_bytes",100}};
        scenario["network"]=net;scenario["window"]=QJsonObject{{"start_ns",0},{"end_ns",5000000000LL},{"follow_up_ns",100000000}};
        QFile f(temp.filePath("scenario.json"));QVERIFY(f.open(QIODevice::WriteOnly));f.write(QJsonDocument(scenario).toJson());f.close();
        Workbench w(root,python);w.setScenario(f.fileName());QSignalSpy done(&w,&Workbench::workerEnded);
        QSignalSpy archived(&w,&Workbench::archiveOpened);
        w.start();w.cancel();QTRY_COMPARE_WITH_TIMEOUT(done.count(),1,90000);
        QCOMPARE(done.first().first().toString(),QString("cancelled"));
        QCOMPARE(archived.count(),0);
        QCOMPARE(readObject(root+"/runs/"+w.runId()+"/result.json")["status"].toString(),QString("cancelled"));
    }
};
QTEST_MAIN(DesktopCheck)
#include "test_workbench.moc"
