#pragma once
#include "archive.h"
#include "frame_trends.h"
#include <QtWidgets>
#include <optional>
#include <memory>

class LiveArchive;
class ProfileRoute;
class NetworkActivityView;

class MediaView : public QWidget {
public:
    explicit MediaView(QWidget *parent=nullptr);
    void bind(const Archive *run);
    void seek(qint64 time);
    void showState(const DisplayState& display);
    void setAngle(double angle){yaw=angle;update();}
    std::function<void(double)> angleChanged;
    const DisplayState& current() const {return state;}
protected:
    void paintEvent(QPaintEvent *) override;
    void mousePressEvent(QMouseEvent *e) override { dragPoint=e->position(); }
    void mouseMoveEvent(QMouseEvent *e) override;
private:
    const Archive *archive=nullptr;
    DisplayState state;
    QPointF dragPoint;
    double yaw=0;
};

class TimelineStrip : public QWidget {
public:
    explicit TimelineStrip(QWidget *parent=nullptr):QWidget(parent){setFixedHeight(25);}
    const Archive *archive=nullptr;
    qint64 cursor=0;
    std::function<void(qint64)> onSeek;
protected:
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent *e) override;
};

class RunPanel : public QWidget {
public:
    explicit RunPanel(QWidget *parent=nullptr);
    void bind(Archive a);
    // Detach child views before releasing the archive they read during playback.
    void clear();
    void seek(qint64 time);
    std::optional<Archive> archive;
    MediaView *media;
    TimelineStrip *timeline;
    FrameTrendView *trends;
    QTabWidget *tabs;
    QLabel *heading,*state,*metrics,*source;
    QTableWidget *queueTable,*frameTable;
    QPlainTextEdit *configuration;
    QLabel *arrivalDetails;
protected:
    void resizeEvent(QResizeEvent *event) override;
private:
    NetworkActivityView *network;
    void fitLabels();
    void showFrameEvidence(int row);
};

class Workbench : public QMainWindow {
    Q_OBJECT
public:
    Workbench(QString root,QString python);
    void start();
    void cancel();
    void openArchive(const QString& path,bool compare=false);
    void seek(qint64 time);
    void setScenario(const QString& path);
    QString runId() const {return activeId;}
    qint64 cursor() const {return position;}
    RunPanel *primary,*secondary;
signals:
    void archiveOpened(bool comparison);
    void workerEnded(QString status);
    void shutdownReady();
    void liveFrameUpdated(qint64 timeNs, int closedFrames);
protected:
    void closeEvent(QCloseEvent *e) override;
private:
    QString root,python,activeId;
    QComboBox *business,*scenario,*environment,*pathOffset,*policy,*speed,*frame,*alignment;
    QWidget *offsetControl;
    QPushButton *startButton,*cancelButton,*play;
    QLabel *status,*timeRead,*profileInfo;
    ProfileRoute *profileRoute;
    QPlainTextEdit *profileDetails;
    QSlider *slider;
    QProcess *worker;
    QHash<QProcess*,QString> backgroundArchives;
    QString foregroundStatus, archiveWarning;
    bool archiving=false;
    QCheckBox *liveEnabled;
    QStackedWidget *resultViews;
    QWidget *liveMonitor,*playbackControls;
    QLabel *liveStatus;
    MediaView *liveMedia;
    FrameTrendView *liveTrends;
    NetworkActivityView *liveNetwork;
    std::shared_ptr<LiveArchive> liveRun;
    bool watchingLive=false, openingLive=false, liveReadFailed=false;
    QTimer progress,playback;
    QElapsedTimer playClock;
    qint64 position=0,end=0;
    bool cancelWanted=false,cancelSent=false,closing=false,shutdownSignaled=false;
    quint64 primaryTicket=0,secondaryTicket=0,launchedTicket=0;
    bool applyingScenario=false;
    // Next source comparison only. Replaying a frozen archive uses its own network and clock.
    struct ChosenPath { QString id; qint64 offsetMs=0; };
    ChosenPath replayChoice, launchedChoice;
    void verifyAndOpen(const QString& path,bool compare,ChosenPath nextChoice);
    void scanScenarios();
    void resetForInputSelection();
    void clearResultViews();
    void selectEnvironment();
    void refreshProfile();
    void selectProfile(int index);
    QDoubleSpinBox *extraBackground;
    QWidget *backgroundControl,*waitControl;
    QComboBox *waitMode,*waitCost;
    QLabel *graceLabel,*costLabel;
    QJsonObject selectedWait;
    void updateWaitControls();
    QSpinBox *grace;
    std::unique_ptr<QTemporaryDir> editedScenario;
    void refreshStatus();
    void refreshLive();
    void showLiveMonitor(bool visible);
    void exportMetrics();
    QProcess* createWorker();
    void updateRunControls();
    void finishWorker();
    void finishShutdownIfIdle();
    void setLoaded(Archive a,bool compare);
    void stopPlayback();
    void seekFrame(RunPanel *panel,qint64 sourceId,qint64 timeNs,bool atClose=false);
    void seekPlayback(qint64 timeNs,std::optional<qint64> closedSource={});
    void chooseArchive(bool compare);
    void report(const QString& text);
    QString resultPath() const;
};
