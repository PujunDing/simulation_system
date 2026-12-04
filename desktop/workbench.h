#pragma once
#include "archive.h"
#include "frame_trends.h"
#include <QtWidgets>
#include <optional>
#include <memory>

class MediaView : public QWidget {
public:
    explicit MediaView(QWidget *parent=nullptr);
    void bind(const Archive *run);
    void seek(qint64 time);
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
protected:
    void closeEvent(QCloseEvent *e) override;
private:
    QString root,python,activeId;
    QComboBox *business,*scenario,*environment,*pathOffset,*policy,*speed,*frame,*alignment;
    QWidget *offsetControl;
    QPushButton *startButton,*cancelButton,*play;
    QLabel *status,*timeRead,*profileInfo;
    QSlider *slider;
    QProcess *worker;
    QTimer progress,playback;
    QElapsedTimer playClock;
    qint64 position=0,end=0;
    bool cancelWanted=false,cancelSent=false,closing=false;
    quint64 primaryTicket=0,secondaryTicket=0;
    // Next source comparison only. Replaying a frozen archive uses its own network and clock.
    struct ChosenPath { QString id; qint64 offsetMs=0; };
    ChosenPath replayChoice, launchedChoice;
    void verifyAndOpen(const QString& path,bool compare,ChosenPath nextChoice);
    void scanScenarios();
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
    void exportMetrics();
    void finishWorker();
    void setLoaded(Archive a,bool compare);
    void stopPlayback();
    void seekFrame(RunPanel *panel,qint64 sourceId,qint64 timeNs,bool atClose=false);
    void seekPlayback(qint64 timeNs,std::optional<qint64> closedSource={});
    void chooseArchive(bool compare);
    void report(const QString& text);
    QString resultPath() const;
};
