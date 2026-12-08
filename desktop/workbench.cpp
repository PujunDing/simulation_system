#include "workbench.h"
#include "scenarios.h"
#include "cupertino.h"
#include "live_run.h"
#include <QFutureWatcher>
#include <QScopedValueRollback>
#include <QtConcurrentRun>
#include <algorithm>
#include <cmath>

namespace {
const QColor ink("#1D1D1F"), muted("#575760");
QString ms(qint64 ns) { return QString::number(ns/1.0e6,'f',3); }
QString reason(QString id) {
    static const QHash<QString,QString> labels{{"complete","完整"},{"deadline","到达接收截止"},{"no_input","无输入"},
        {"end_of_follow_up","随访结束"},{"dependency_missing","参考缺失"},{"wait_gain_exhausted","等待增益耗尽"}};
    return labels.value(id,id);
}
QString stateText(QString id) {
    static const QHash<QString,QString> labels{{"new","新帧"},{"repeat","保持上一帧"},{"initial_wait","首帧等待"},
        {"frame_closed","窗口已关闭"},{"frame_delivered","已交付"},{"frame_generated","接收中"}};
    return labels.value(id,"等待生成");
}
QString measure(const QJsonObject& value,const QString& unit) {
    if (!value["sample_count"].toInteger() || !value["value"].isDouble()) return "无有效样本";
    return QString("%1%2（n=%3）").arg(value["value"].toDouble(),0,'f',1).arg(unit).arg(value["sample_count"].toInteger());
}
QTableWidget* table(QStringList headers) {
    auto *widget=new QTableWidget;
    widget->setColumnCount(headers.size());widget->setHorizontalHeaderLabels(headers);
    widget->setEditTriggers(QAbstractItemView::NoEditTriggers);widget->setSelectionBehavior(QAbstractItemView::SelectRows);
    widget->verticalHeader()->hide();widget->setAlternatingRowColors(true);
    return widget;
}
void putRow(QTableWidget *table,const QStringList& values) {
    int row=table->rowCount();table->insertRow(row);
    for(int i=0;i<values.size();++i)table->setItem(row,i,new QTableWidgetItem(values[i]));
}
QString stamp(QJsonValue v){return v.isDouble()?ms(v.toInteger()):"—";}
QString timeStamp(qint64 t) {return t<0 ? QString("—") : ms(t)+" ms";}
void caption(QPainter& p,QRectF rect,const QString& text) {
    p.setPen(muted); p.drawText(rect.adjusted(8,8,-8,-8),Qt::AlignCenter | Qt::TextWordWrap,text);
}
}

namespace {
enum class RouteNode { Capture, Router, Cloud, Headset };

RouteNode routeNode(bool downlink, int index) {
    if (index==1 || index==2) return RouteNode::Router;
    if ((downlink && index==0) || (!downlink && index==3)) return RouteNode::Cloud;
    return downlink ? RouteNode::Headset : RouteNode::Capture;
}

void paintRouteIcon(QPainter& painter, RouteNode node, const QRectF& bounds) {
    static const std::array<QPixmap,4> images{
        QPixmap(":/workbench/icons/network-capture.png"),
        QPixmap(":/workbench/icons/network-router.png"),
        QPixmap(":/workbench/icons/network-cloud.png"),
        QPixmap(":/workbench/icons/network-headset.png")
    };
    const auto& icon=images[static_cast<size_t>(node)];
    const auto size=QSizeF(icon.size()).scaled(bounds.size(),Qt::KeepAspectRatio);
    QRectF target(QPointF(),size);
    target.moveCenter(bounds.center());
    painter.drawPixmap(target,icon,icon.rect());
}
}

class ProfileRoute : public QWidget {
public:
    ProfileRoute() {
        setObjectName("profileRoute");
        setFixedSize(226,47);
        setAccessibleDescription("箭头表示媒体数据的传输方向");
    }

    void setDownlink(bool value) {
        downlink=value;
        setAccessibleName(downlink?"视频下行，从云端经 R2、R1 到头显":"点云上行，从采集端经 R1、R2 到云端");
        setToolTip(accessibleName());
        update();
    }

    static QStringList labels(bool down) {
        return down ? QStringList{"云端","R2","R1","头显"} : QStringList{"采集端","R1","R2","云端"};
    }

protected:
    void paintEvent(QPaintEvent *) override {
        const auto names=labels(downlink);
        QPainter painter(this);
        painter.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
        painter.setPen(QPen(QColor("#839AB4"),1.1,Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin));
        for(int i=0;i<3;++i) {
            const qreal left=42+58*i, right=left+24;
            painter.drawLine(QPointF(left,15),QPointF(right,15));
            painter.drawPolyline(QPolygonF{{{right-4,12},{right,15},{right-4,18}}});
        }
        QFont labelFont=font();
        labelFont.setPointSizeF(9);
        painter.setFont(labelFont);
        for(int i=0;i<4;++i) {
            const qreal center=25+58*i;
            paintRouteIcon(painter,routeNode(downlink,i),QRectF(center-14,2,28,25));
            painter.setPen(ink);
            painter.drawText(QRectF(center-23,29,46,16),Qt::AlignCenter,names[i]);
        }
    }

private:
    bool downlink=false;

};

class NetworkActivityView : public QWidget {
public:
    explicit NetworkActivityView(QWidget *parent=nullptr): QWidget(parent) {
        setMinimumWidth(275);
        setFixedHeight(136);
        setAccessibleName("网络链路");
        bind(nullptr);
    }

    void bind(const Archive *value, bool monitoring=false) {
        run = value;
        live = monitoring;
        seek(0);
    }

    void seek(qint64 timeNs, bool unavailable=false) {
        cursor = timeNs;
        window.reset();
        if (run && !unavailable) {
            const auto *sample = run->networkActivity.at(cursor);
            if (sample && cursor - sample->endNs <= 250'000'000) window = *sample;
        }
        status = unavailable || (run && !live && run->networkActivity.windows().isEmpty())
            ? QString("无链路记录") : QString("等待链路数据");
        const bool down = run && !run->cloud();
        QString details = run ? ProfileRoute::labels(down).join(" → ") : QString();
        if (window) {
            details += QString("\n统计窗 %1–%2 ms").arg(ms(window->startNs), ms(window->endNs));
            const auto& hops = down ? window->downlink : window->uplink;
            for (int i = 0; i < 3; ++i)
                details += QString("\n第 %1 跳：发出 %2 B，接收 %3 B，接收错误 %4，队列丢弃 %5")
                    .arg(i+1).arg(hops[i].txBytes).arg(hops[i].rxBytes)
                    .arg(hops[i].receiveErrors).arg(hops[i].queueDrops);
            details += QString("\n核心队列峰值 %1 kB").arg(hops[1].queuePeakBytes/1000.,0,'f',1);
        } else {
            details += "\n" + status;
        }
        setAccessibleDescription(details);
        setToolTip(details);
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override {
        QPainter painter(this);
        painter.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
        const auto card=QRectF(rect()).adjusted(2,1,-2,-1);
        QLinearGradient glass(card.topLeft(),card.bottomLeft());
        glass.setColorAt(0,QColor("#FAFCFF"));
        glass.setColorAt(1,QColor("#EDF3FA"));
        painter.setPen(Qt::NoPen);
        painter.setBrush(glass);
        painter.drawRoundedRect(card,13,13);

        const auto labelFont=painter.font();
        QFont titleFont=labelFont;
        titleFont.setWeight(QFont::DemiBold);
        painter.setFont(titleFont);
        const QRectF header(15,7,width()-30,22);
        painter.setPen(ink);
        painter.drawText(header,Qt::AlignLeft|Qt::AlignVCenter,"网络链路");
        painter.setFont(labelFont);
        painter.setPen(muted);
        painter.drawText(header,Qt::AlignRight|Qt::AlignVCenter,
                         window ? QString("%1 s").arg(window->endNs/1.e9,0,'f',3) : status);
        if (!run) return;

        const bool down=!run->cloud();
        const auto labels=ProfileRoute::labels(down);
        const auto step=(width()-86.)/3.;
        const std::array<QPointF,4> centers{
            QPointF{43,65}, QPointF{43+step,60}, QPointF{43+2*step,60}, QPointF{43+3*step,65}
        };

        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor("#E8F0FA"));
        const auto coreBand=QRectF(centers[1].x()-27,43,step+54,35);
        painter.drawRoundedRect(coreBand,15,15);
        const std::array<HopActivity,3> hops=window ? (down ? window->downlink : window->uplink)
                                                      : std::array<HopActivity,3>{};
        for (int hop=0;hop<3;++hop) {
            const auto from=centers[hop]+QPointF(22,0);
            const auto to=centers[hop+1]-QPointF(22,0);
            paintLink(painter,from,to,hops[hop],hop);
            if (window) {
                const auto mbps=hops[hop].txBytes*8000./(window->endNs-window->startNs);
                const auto x=(from.x()+to.x())/2.;
                painter.setPen(QColor("#3B5B7D"));
                painter.drawText(QRectF(x-38,29,76,18),Qt::AlignCenter,
                                 QString("%1 Mbps").arg(mbps,0,'f',1));
            }
        }
        for (int index=0;index<4;++index) {
            const auto node=routeNode(down,index);
            const auto center=centers[index];
            QRectF bounds(center.x()-22,center.y()-19,44,38);
            if (node==RouteNode::Router) bounds.adjust(0,5,0,-5);
            paintRouteIcon(painter,node,bounds);
            painter.setPen(ink);
            painter.drawText(QRectF(center.x()-30,86,60,18),Qt::AlignCenter,labels[index]);
        }
        if (window) paintQueue(painter,hops[1]);
    }

private:
    void paintLink(QPainter& painter, QPointF from, QPointF to, const HopActivity& hop, int index) const {
        const auto mid=(from.x()+to.x())/2.;
        QPainterPath rail(from);
        rail.cubicTo(mid,from.y(),mid,to.y(),to.x(),to.y());
        const bool active=hop.txBytes>0 || hop.rxBytes>0;
        const QColor rim(active ? "#B6CEE8" : "#DCE6F0");
        const QColor track(active ? "#517AA7" : "#A6B9CC");
        const auto pen=[](const QBrush& brush, qreal width) {
            return QPen(brush,width,Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin);
        };
        painter.setBrush(Qt::NoBrush);
        painter.setPen(pen(rim,5));
        painter.drawPath(rail);
        painter.setPen(pen(track,1.65));
        painter.drawPath(rail);
        const auto marker=rail.pointAtPercent(.85);
        painter.drawPolyline(QPolygonF{{{marker.x()-3,marker.y()-3},marker,{marker.x()-3,marker.y()+3}}});

        if (!active) return;
        // This pulse represents a recent activity window. Its visual phase depends
        // only on the simulation cursor, so freezing or seeking also freezes or seeks it.
        constexpr qint64 periodNs=580'000'000;
        const auto phase=((cursor+periodNs-index*100'000'000)%periodNs)/double(periodNs);
        const auto tip=rail.pointAtPercent(phase);
        QLinearGradient highlight(tip.x()-20,tip.y(),tip.x()+5,tip.y());
        highlight.setColorAt(0,QColor(119,181,246,0));
        highlight.setColorAt(.69,QColor(88,163,242,180));
        highlight.setColorAt(.81,QColor("#E8F6FF"));
        highlight.setColorAt(1,QColor(147,197,250,0));
        painter.setPen(pen(highlight,3.5));
        painter.drawPath(rail);
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor("#DDF0FF"));
        painter.drawEllipse(tip,2.4,2.4);
    }

    void paintQueue(QPainter& painter, const HopActivity& core) const {
        const bool issue=core.receiveErrors || core.queueDrops;
        const QColor mutedBlue("#526983"), warning("#A4591A");
        const QRectF footer(12,109,width()-24,19);
        painter.setPen(Qt::NoPen);
        painter.setBrush(issue ? QColor("#FFF1DF") : QColor("#F8FBFF"));
        painter.drawRoundedRect(footer,7,7);
        const auto text=QString("核心队列峰值 %1 kB  ·  丢弃 %2  ·  接收错误 %3")
            .arg(core.queuePeakBytes/1000.,0,'f',1).arg(core.queueDrops).arg(core.receiveErrors);
        painter.setPen(issue ? warning : mutedBlue);
        painter.drawText(footer.adjusted(8,0,-8,0),Qt::AlignCenter,
                         painter.fontMetrics().elidedText(text,Qt::ElideRight,int(footer.width())-16));
    }

    const Archive *run=nullptr;
    std::optional<ActivityWindow> window;
    QString status;
    qint64 cursor=0;
    bool live=false;
};

MediaView::MediaView(QWidget *parent):QWidget(parent) {
    setMinimumSize(295,190);
    setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Expanding);
}
void MediaView::bind(const Archive *a) { archive=a; yaw=0; seek(0); }
void MediaView::seek(qint64 t) { state=archive?archive->at(t):DisplayState{}; update(); }
void MediaView::showState(const DisplayState& display) {state=display;update();}
void MediaView::mouseMoveEvent(QMouseEvent *e) {
    if (archive && archive->cloud() && (e->buttons() & Qt::LeftButton)) {
        yaw+=(e->position().x()-dragPoint.x())*.012; dragPoint=e->position(); update();
        if(angleChanged)angleChanged(yaw);
    }
}
void MediaView::paintEvent(QPaintEvent *) {
    QPainter p(this);
    p.fillRect(rect(),Qt::white);
    if (!archive) {caption(p,rect(),"打开运行归档或开始仿真"); return;}
    const auto eyes=archive->eyes.value(state.source);
    auto points=archive->previewPoints(state.source);
    struct PreviewPoint { QPointF xy; QColor color; bool recovered; };
    QVector<PreviewPoint> geometry; QRectF bounds;
    qsizetype receivedSamples=0;
    if (archive->cloud()) {
        geometry.reserve(points.size());
        double minX=1e20,minY=1e20,maxX=-1e20,maxY=-1e20;
        for (const auto& v:points) {
            auto a=v.toArray();
            if(a.size()<7)continue;
            QPointF point(std::cos(yaw)*a[0].toDouble()+std::sin(yaw)*a[2].toDouble(),-a[1].toDouble());
            const bool recovered=state.units.contains(a[6].toInteger());
            receivedSamples+=recovered;
            geometry.append({point,QColor(a[3].toInt(),a[4].toInt(),a[5].toInt()),recovered});
            minX=std::min(minX,point.x()); maxX=std::max(maxX,point.x());
            minY=std::min(minY,point.y()); maxY=std::max(maxY,point.y());
        }
        if (!geometry.isEmpty()) bounds=QRectF(minX,minY,std::max(1.,maxX-minX),std::max(1.,maxY-minY));
    }
    for (int side=0;side<2;++side) {
        int half=width()/2;
        QRectF cell(side*half+3,0,half-6,height());
        QString label=side?"右眼":"左眼";
        if(archive->cloud()) {
            label=side?"接收恢复预览":"源点云预览";
            if(!geometry.isEmpty())label+=QString(" · %1 点").arg(QLocale().toString(side?receivedSamples:geometry.size()));
        }
        p.setPen(ink);p.drawText(cell.adjusted(4,0,-4,0),Qt::AlignTop|Qt::AlignHCenter,label);
        QRectF canvas=cell.adjusted(0,28,0,-1);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(Qt::NoPen);p.setBrush(QColor("#F5F5F7"));p.drawRoundedRect(canvas,10,10);
        if (state.tx<0) {caption(p,canvas,archive->cloud()?"等待帧生成":"等待首个双目帧");continue;}
        if (archive->cloud()) {
            if (geometry.isEmpty()) { caption(p,canvas,"该帧无空间样本"); continue; }
            if (side && state.units.isEmpty()) { caption(p,canvas,"当前无已恢复组"); continue; }
            double scale=.89*std::min(canvas.width()/bounds.width(),canvas.height()/bounds.height());
            for (const auto& point:geometry) {
                if(side && !point.recovered)continue;
                auto screen=(point.xy-bounds.center())*scale+canvas.center();
                p.fillRect(QRectF(screen,QSizeF(2,2)),point.color);
            }
        } else {
            QString path=side?eyes.second:eyes.first;
            if (path.isEmpty()) {caption(p,canvas,QString("AU %1\n未附该眼图像").arg(state.source));continue;}
            QPixmap image;
            if (!QPixmapCache::find(path,&image)) {image.load(path); if(!image.isNull())QPixmapCache::insert(path,image);}
            if (image.isNull()) {caption(p,canvas,"素材图像读取失败");continue;}
            auto size=image.size().scaled(canvas.size().toSize(),Qt::KeepAspectRatio);
            QRectF target(QPointF(),size); target.moveCenter(canvas.center());
            p.setRenderHint(QPainter::SmoothPixmapTransform);p.drawPixmap(target,image,image.rect());
        }
    }
}

void TimelineStrip::paintEvent(QPaintEvent*) {
    if(!archive || !archive->endNs)return;
    QPainter p(this);double scale=width()/static_cast<double>(archive->endNs);
    p.fillRect(QRect(0,3,width(),10),QColor("#e5ebeb"));
    for(int i=0;i<archive->marks.size();++i){
        auto [t,status]=archive->marks[i];
        int x=std::clamp(qRound(t*scale),0,width()-1);
        if(archive->cloud()) {
            p.fillRect(x,2,3,12,status=="complete"?QColor("#4F60CF"):QColor("#F25900"));
        }else{
            auto next=i+1<archive->marks.size()?archive->marks[i+1].first:archive->endNs;
            QColor color=status=="new"?QColor("#4F60CF"):(status=="repeat"?QColor("#FFB801"):QColor("#808080"));
            p.fillRect(x,3,std::max(1,qRound(next*scale)-x),10,color);
        }
    }
    for(int bin:archive->backgroundBins)p.fillRect(bin*width()/512,16,std::max(1,width()/512+1),3,muted);
    p.setPen(QPen(Qt::black,2));auto at=std::clamp(qRound(cursor*scale),0,width()-1);p.drawLine(at,0,at,22);
}
void TimelineStrip::mousePressEvent(QMouseEvent *e) {
    if(archive && onSeek && width()>0)onSeek(qRound64(archive->endNs*e->position().x()/width()));
}
RunPanel::RunPanel(QWidget *parent):QWidget(parent) {
    setObjectName("resultCard");setAttribute(Qt::WA_StyledBackground);
    auto *layout=new QVBoxLayout(this); layout->setContentsMargins(14,10,14,10);layout->setSpacing(4);
    heading=new QLabel("运行视图"); heading->setObjectName("panelTitle");
    state=new QLabel("尚未加载归档"); state->setWordWrap(true);
    state->setToolTip("当前点云帧的按期可用源字节按原业务截止前的应用交付计。网络恢复量和宽限内延迟交付另列。");
    metrics=new QLabel; metrics->setWordWrap(true); metrics->setTextInteractionFlags(Qt::TextSelectableByMouse);
    media=new MediaView;timeline=new TimelineStrip;
    source=new QLabel; source->setObjectName("sourceLabel"); source->setWordWrap(true);
    tabs=new QTabWidget;tabs->tabBar()->setExpanding(false);
    tabs->tabBar()->setUsesScrollButtons(true);tabs->setDocumentMode(true);tabs->addTab(media,"媒体回放");
    auto *trendPage=new QWidget;
    auto *trendLayout=new QVBoxLayout(trendPage);
    trendLayout->setContentsMargins(0,4,0,0);trendLayout->setSpacing(4);
    network=new NetworkActivityView;network->setObjectName("archiveNetwork");
    trends=new FrameTrendView;
    trendLayout->addWidget(network);trendLayout->addWidget(trends,1);
    tabs->addTab(trendPage,"传输曲线");
    queueTable=table({"方向","队列","流量","提交 B","出队 B","丢弃 B","平均等待 ms（样本数）"});
    frameTable=table({"发送帧","源帧","生成 ms","释放 ms","交付 ms","硬截止 ms","关闭原因","交付 B"});
    configuration=new QPlainTextEdit;configuration->setReadOnly(true);
    auto *framePage=new QWidget;auto *frameLayout=new QVBoxLayout(framePage);frameLayout->setContentsMargins(4,6,4,6);
    arrivalDetails=new QLabel;arrivalDetails->setWordWrap(true);arrivalDetails->setTextInteractionFlags(Qt::TextSelectableByMouse);
    arrivalDetails->setObjectName("arrivalDetails");
    frameLayout->addWidget(frameTable,1);frameLayout->addWidget(arrivalDetails);
    connect(frameTable,&QTableWidget::currentCellChanged,this,[this](int row,int,int,int){showFrameEvidence(row);});
    tabs->addTab(queueTable,"瓶颈队列");tabs->addTab(framePage,"逐帧交付");tabs->addTab(configuration,"场景快照");
    layout->addWidget(heading);layout->addWidget(metrics);layout->addWidget(tabs,1);
    layout->addWidget(state);layout->addWidget(timeline);layout->addWidget(source);
    connect(tabs,&QTabWidget::currentChanged,this,[this,trendPage]{
        const bool showMediaDetails=tabs->currentWidget()!=trendPage;
        state->setVisible(showMediaDetails);
        timeline->setVisible(showMediaDetails);
        source->setVisible(showMediaDetails);
    });
}
void RunPanel::fitLabels() {
    const int usable=std::max(260,width()-layout()->contentsMargins().left()-layout()->contentsMargins().right());
    for(auto *label:{metrics,state,source}) {
        const QString text=label->text();
        const int lines=text.count('\n')+1;
        const int h=label->fontMetrics().boundingRect(QRect(0,0,usable,10000),Qt::TextWordWrap,text).height();
        label->setFixedHeight(text.isEmpty()?0:std::max(lines*label->fontMetrics().lineSpacing(),h)+4);
    }
}
void RunPanel::resizeEvent(QResizeEvent *event) {
    QWidget::resizeEvent(event);fitLabels();
}
void RunPanel::bind(Archive a) {
    archive=std::move(a); auto& run=*archive;
    static const QHash<QString,QString> policies={{"A_fifo","FIFO"},{"B_marked_fifo","标记 + FIFO"},{"C_marked_wrr","标记 + WRR"}};
    const auto condition=run.summary["network_condition"].toObject();
    const auto direction=condition["media_direction"].toString();
    const auto capacity=run.scenario["network"].toObject()[direction].toObject()["core"].toObject()["capacity_mbps"].toDouble();
    QString path=condition["paper_environment"].toString(QString("%1 Mbps").arg(capacity));
    if(condition["path_offset_ms"].toInteger())
        path+=QString(" · 起点 %1 ms").arg(condition["path_offset_ms"].toInteger());
    if(condition["background_mode"]=="constant")
        path+=QString(" · 背景 %1 Mbps").arg(condition["background_mbps"].toDouble());
    else if(condition["background_mode"]=="trace")path+=" · 背景轨迹";
    heading->setWordWrap(true);
    heading->setText((run.cloud()?QString("点云上行"):QString("双目下行"))+"   ·   "+policies.value(run.comparison,run.comparison)+"   ·   "+path);
    heading->setToolTip(run.id);
    auto summary=run.summary;
    metrics->setText(QString("接收吞吐 %1 Mbps   ·   按期有效吞吐 %2 Mbps")
        .arg(summary["receiver_ip_throughput_mbps"].toDouble(),0,'f',2)
        .arg(summary["on_time_source_goodput_mbps"].toDouble(),0,'f',2));
    auto stereo=summary["stereo_video"].toObject();auto cloud=summary["point_cloud"].toObject();
    QString mainMetric=run.cloud() ? "观测窗 · 各帧等权均值    关键区域 "+measure(cloud["critical_on_time_recovery_pct"].toObject(),"%")+
        "   ·   普通区域 "+measure(cloud["ordinary_on_time_recovery_pct"].toObject(),"%"):
        "按期新显 "+measure(stereo["on_time_new_display_pct"].toObject(),"%")+
        QString("   ·   重复显示 %1 ms").arg(stereo["repeat_duration_ms"].toDouble(),0,'f',1);
    qint64 ordinary=0,background=0;
    queueTable->setRowCount(0);
    for(auto row:run.queues) {
        const auto size=row["dequeued_wire_bytes"].toInteger();
        if(row["traffic"]=="ordinary_media")ordinary+=size;
        if(row["traffic"]=="background")background+=size;
        putRow(queueTable,{row["direction"].toString(),row["queue_class"].toString(),row["traffic"].toString(),
            QString::number(row["offered_wire_bytes"].toInteger()),QString::number(size),
            QString::number(row["admission_drop_wire_bytes"].toInteger()),measure(row["mean_wait_ms"].toObject(),"")});
    }
    metrics->setText(mainMetric+"\n"+metrics->text()+QString("\n普通媒体 / 背景出队   %1 / %2 kB").arg(ordinary/1000.,0,'f',1).arg(background/1000.,0,'f',1));
    frameTable->setRowCount(0);
    for(auto f:run.frames)putRow(frameTable,{QString::number(f["tx_frame_id"].toInteger()),QString::number(f["source_frame_id"].toInteger()),
        stamp(f["generated_ns"]),stamp(f["release_ns"]),stamp(f["delivered_ns"]),stamp(f["hard_deadline_ns"]),
        reason(f["close_reason"].toString()),QString::number(f["source_bytes"].toInteger())});
    queueTable->resizeColumnsToContents();frameTable->resizeColumnsToContents();
    frameTable->setCurrentCell(0,0);showFrameEvidence(0);
    configuration->setPlainText(QString::fromUtf8(QJsonDocument(run.scenario).toJson()));
    source->setText(run.cloud()?(run.hasPointPreview()?"归档空间采样 · 按恢复组筛选 · 拖动可旋转":"归档未附点云空间样本"):
        QString("%1 · %2 × %3 编码负载 · %4").arg(run.codec.toUpper()).arg(run.width).arg(run.height)
        .arg(run.eyes.isEmpty()?"仅有 AU 轨迹，未附画面":run.eyeSource));
    metrics->setSizePolicy(QSizePolicy::Preferred,QSizePolicy::Minimum);
    timeline->archive=&run;
    timeline->setToolTip(run.cloud()?"蓝：完整交付；橙：部分交付；下行刻痕：背景包入队。点击定位。":
                                  "灰：首帧等待；蓝：新帧；黄：保持上一帧；下行刻痕：背景包入队。点击定位。");
    media->bind(&run);network->bind(&run);trends->bind(run);seek(0);
}
void RunPanel::clear() {
    media->bind(nullptr);
    network->bind(nullptr);
    timeline->archive=nullptr;
    timeline->cursor=0;
    timeline->setToolTip({});
    timeline->update();
    trends->bind(Archive{});
    archive.reset();
    heading->setText("运行视图");
    heading->setToolTip({});
    state->setText("尚未加载归档");
    metrics->clear();
    source->clear();
    queueTable->setRowCount(0);
    frameTable->setRowCount(0);
    configuration->clear();
    showFrameEvidence(-1);
    arrivalDetails->setToolTip({});
    tabs->setCurrentWidget(media);
    fitLabels();
}
void RunPanel::showFrameEvidence(int row) {
    if(!archive || !archive->cloud() || row<0 || row>=archive->frames.size()){
        arrivalDetails->clear();arrivalDetails->hide();return;
    }
    arrivalDetails->show();
    const auto& f=archive->frames[row];auto tx=f["tx_frame_id"].toInteger();
    auto evidence=archive->arrivals.value(tx);auto close=f["frame_closed_ns"].toInteger();
    const auto wait=archive->waitChecks.value(tx);
    auto original=f["hard_deadline_ns"].toInteger();
    auto limit=wait.receiverDeadline>=0?wait.receiverDeadline:
        original+archive->scenario["receiver_wait"].toObject()["extra_ns"].toInteger();
    auto waited=evidence.first>=0 && evidence.beforeClose>=0 ? close-evidence.first : -1;
    auto silence=evidence.beforeClose>=0 ? close-evidence.beforeClose : -1;
    arrivalDetails->setText(QString("源帧 %1 · 发送帧 %2    %3\n"
        "收到首包 %4    关闭前末包 %5    关闭 %6    原业务截止 %7\n"
        "首包至关闭 %8    末包至关闭 %9    随访末包 %10（关闭后 %11 包）")
        .arg(f["source_frame_id"].toInteger()).arg(tx).arg(reason(f["close_reason"].toString()),
        timeStamp(evidence.first),timeStamp(evidence.beforeClose),timeStamp(close),
        timeStamp(f["hard_deadline_ns"].toInteger()),timeStamp(waited),timeStamp(silence),
        timeStamp(evidence.last)).arg(evidence.afterCloseCount));
    arrivalDetails->setText(arrivalDetails->text()+QString("    实验接收上限 %1").arg(timeStamp(limit)));
    if(wait.checks>=0) {
        QString basis=wait.startMode=="history"?QString("历史 %1 帧").arg(wait.history):
                      wait.startMode=="cold_start"?QString("冷启动"):
                      wait.startMode=="adaptive_probe"?QString("自适应探测"):
                      wait.startMode=="hold_to_deadline"?QString("等待至接收上限"):"未记录首包";
        arrivalDetails->setText(arrivalDetails->text()+QString("\n%1 · 首个软截止 %2    实际检查 %3 次 · 续等 %4 次    续等后新增 %5 组 / %6 B")
            .arg(basis,timeStamp(wait.softDeadline)).arg(wait.checks).arg(wait.extensions).arg(wait.extraUnits).arg(QLocale().toString(wait.extraBytes)));
    } else arrivalDetails->setText(arrivalDetails->text()+"\n该归档未记录逐次软检查。");
    QString tooltip="到达时刻取接收端 packet_received 的媒体、帧描述和修复包。"
        "同一时刻按事件序号区分关闭前后；随访末包包含接收窗关闭后的尾包。末包至关闭是观测到的无新媒体包间隔。";
    if(!wait.decisions.isEmpty())tooltip+="\n"+wait.decisions.join("\n");
    arrivalDetails->setToolTip(tooltip);
}
void RunPanel::seek(qint64 t) {
    if (!archive) return;
    auto previous=media->current().tx;
    media->seek(t);timeline->cursor=t;timeline->update();trends->seek(t);network->seek(t);
    auto s=media->current();
    auto text=stateText(s.outcome);
    if(s.tx>=0) text+=QString("   ·   发送帧 %1   /   源帧 %2").arg(s.tx).arg(s.source);
    if (archive->cloud() && s.tx>=0) {
        auto frame=std::find_if(archive->frames.begin(),archive->frames.end(),[&](auto f){return f["tx_frame_id"].toInteger()==s.tx;});
        if(frame!=archive->frames.end()){
            if(previous!=s.tx) {
                frameTable->setCurrentCell(int(frame-archive->frames.begin()),0);
                QTimer::singleShot(0,frameTable,[this]{
                    if(frameTable->isVisible() && frameTable->currentItem())
                        frameTable->scrollToItem(frameTable->currentItem(),QAbstractItemView::PositionAtCenter);
                });
            }
            const auto& f=*frame;
            const auto total=f["total_source_bytes"].toInteger();
            const auto allGroups=archive->sourceGroupCounts.value(s.source);
            const auto delivered=f["delivered_ns"];
            if(f["frame_closed_ns"].toInteger()<=t && delivered.isDouble() && t<delivered.toInteger()) {
                text+="\n接收窗口已关闭 · 等待应用交付";
            } else if(f["frame_closed_ns"].toInteger()<=t) {
                bool timely=delivered.isDouble() && delivered.toInteger()<=f["hard_deadline_ns"].toInteger();
                const auto available=timely?f["source_bytes"].toInteger():0;
                const auto groups=timely?f["unit_ids"].toArray().size():0;
                text+="   ·   "+reason(f["close_reason"].toString());
                const bool late=delivered.isDouble() && !timely;
                text+="\n"+(late?QString("本帧原截止前交付应用的源字节 "):QString("本帧按期可用源字节 "));
                text+=QString("%1%（%2 / %3 B）   ·   %4 / %5 组").arg(total?100.0*available/total:0.,0,'f',2)
                    .arg(QLocale().toString(available),QLocale().toString(total)).arg(groups).arg(allGroups);
                if(late) {
                    const auto evidence=archive->waitChecks.value(s.tx);
                    if(evidence.originalBytes>=0)
                        text+=QString("\n原截止时接收端已恢复 %1%（%2 B） · %3 / %4 组")
                            .arg(100.0*evidence.originalBytes/total,0,'f',2).arg(QLocale().toString(evidence.originalBytes))
                            .arg(evidence.originalUnits).arg(allGroups);
                    const auto finalSize=f["source_bytes"].toInteger();
                    text+=QString("\n原截止后交付 · 最终源字节 %1%（%2 / %3 B）   ·   %4 / %5 组")
                        .arg(100.0*finalSize/total,0,'f',2).arg(QLocale().toString(finalSize),
                            QLocale().toString(total)).arg(f["unit_ids"].toArray().size()).arg(allGroups);
                }
            } else {
                text+=QString("\n本帧待交付   ·   已恢复 %1 / %2 组").arg(s.units.size()).arg(allGroups);
            }
        }
    }
    state->setText(text);fitLabels();
}

Workbench::Workbench(QString project,QString interpreter):root(QDir(project).absolutePath()),python(interpreter) {
    Q_INIT_RESOURCE(workbench);
    setWindowIcon(QIcon(QStringLiteral(":/workbench/icons/app.png")));
    // The offscreen backend has no system font collection; use the same CJK face as Windows.
    static const int fontId=QFontDatabase::addApplicationFont(QDir(qEnvironmentVariable("WINDIR","C:/Windows")).filePath("Fonts/msyh.ttc"));
    if (fontId>=0) {
        auto families=QFontDatabase::applicationFontFamilies(fontId);
        if(!families.isEmpty())QApplication::setFont(QFont(families.front(),10));
    }
    setWindowTitle("沉浸式媒体传输实验台");resize(1220,800);
    auto *main=new QWidget;main->setObjectName("canvas");setCentralWidget(main);
    auto *column=new QVBoxLayout(main);column->setContentsMargins(20,12,20,8);column->setSpacing(7);
    auto *toolbar=new QHBoxLayout;
    auto *title=new QLabel("沉浸式媒体传输实验台");title->setObjectName("title");
    toolbar->addWidget(title);toolbar->addStretch();
    auto *load=new QPushButton("打开归档");auto *compare=new QPushButton("同刻对照");
    auto *save=new QPushButton("导出指标");
    liveEnabled=new QCheckBox("实时监看");liveEnabled->setObjectName("liveEnabled");liveEnabled->setChecked(true);
    liveEnabled->setToolTip("按仿真时钟同步显示接收画面与逐帧曲线。关闭后按仿真器原速运行。");
    toolbar->addWidget(liveEnabled);
    toolbar->addWidget(load);toolbar->addWidget(compare);toolbar->addWidget(save);column->addLayout(toolbar);
    connect(save,&QPushButton::clicked,this,&Workbench::exportMetrics);
    auto *controls=new QHBoxLayout;
    business=new QComboBox;business->setObjectName("businessChoice");
    business->addItem("体积视频 · VoBREE","vobree_uplink");business->addItem("VR 双目 · WebRTC","webrtc_stereo_downlink");
    scenario=new QComboBox;scenario->setObjectName("scenarioChoice");scenario->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    scenario->setMinimumContentsLength(16);
    scenario->setPlaceholderText("未准备预设媒体");
    environment=new QComboBox;environment->setObjectName("environmentChoice");
    environment->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    environment->setMinimumContentsLength(20);
    environment->addItem("沿用场景网络",QString());
    const QDir envDir(root+"/configs/vobree/environments");
    const QString catalogFile=envDir.filePath("catalog.json");
    if(QFileInfo::exists(catalogFile))for(const auto& entry:readObject(catalogFile)["entries"].toArray()){
        auto row=entry.toObject();
        environment->addItem(row["label"].toString(),row["id"].toString());
        environment->setItemData(environment->count()-1,row,Qt::UserRole+1);
    }
    auto *browse=new QPushButton("载入场景");
    policy=new QComboBox;policy->addItem("A · FIFO","A_fifo");policy->addItem("B · 标记 + FIFO","B_marked_fifo");policy->addItem("C · 标记 + WRR","C_marked_wrr");
    startButton=new QPushButton("运行仿真");startButton->setObjectName("start");
    cancelButton=new QPushButton("取消");cancelButton->setEnabled(false);
    auto *settings=new QFrame;settings->setObjectName("settingsCard");
    auto *form=new QVBoxLayout(settings);form->setContentsMargins(14,10,14,10);form->setSpacing(6);
    column->addWidget(settings);
    auto field=[controls](const QString& label,QComboBox *control,int stretch){
        auto *group=new QVBoxLayout;group->setSpacing(3);
        auto *caption=new QLabel(label);caption->setObjectName("fieldLabel");caption->setBuddy(control);
        control->setAccessibleName(label);group->addWidget(caption);group->addWidget(control);controls->addLayout(group,stretch);
    };
    field("传输业务",business,0);field("媒体与配置",scenario,3);
    field("网络环境",environment,4);field("队列策略",policy,0);
    toolbar->insertWidget(2,browse);toolbar->addSpacing(6);toolbar->addWidget(startButton);toolbar->addWidget(cancelButton);
    form->addLayout(controls);
    auto *parameters=new QHBoxLayout;
    parameters->setSpacing(10);
    profileRoute=new ProfileRoute;
    profileRoute->hide();
    parameters->addWidget(profileRoute);
    profileInfo=new QLabel;
    profileInfo->setObjectName("profileInfo");
    profileInfo->setTextFormat(Qt::PlainText);
    parameters->addWidget(profileInfo);
    auto *detailsButton=new QPushButton("参数详情");detailsButton->setObjectName("profileDetailsButton");
    parameters->addWidget(detailsButton);
    parameters->addStretch();
    auto *detailsDialog=new QDialog(this);
    detailsDialog->setObjectName("profileDetailsDialog");detailsDialog->setWindowTitle("场景参数");
    detailsDialog->resize(430,304);
    detailsDialog->setStyleSheet("QDialog#profileDetailsDialog { background: #F5F5F7; }"
        "QPlainTextEdit#profileDetailsText { border: 1px solid #E2E2E8; border-radius: 9px; padding: 8px 10px; }");
    auto *detailsLayout=new QVBoxLayout(detailsDialog);detailsLayout->setContentsMargins(14,12,14,12);
    profileDetails=new QPlainTextEdit;
    profileDetails->setObjectName("profileDetailsText");profileDetails->setAccessibleName("场景参数");
    profileDetails->setReadOnly(true);profileDetails->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    detailsLayout->addWidget(profileDetails);
    auto *detailsActions=new QDialogButtonBox(QDialogButtonBox::Close);
    detailsActions->button(QDialogButtonBox::Close)->setText("关闭");
    detailsLayout->addWidget(detailsActions);
    connect(detailsActions,&QDialogButtonBox::rejected,detailsDialog,&QDialog::reject);
    connect(detailsButton,&QPushButton::clicked,detailsDialog,&QDialog::show);
    connect(detailsDialog,&QDialog::finished,detailsButton,[detailsButton]{detailsButton->setFocus();});
    backgroundControl=new QWidget;auto *extra=new QVBoxLayout(backgroundControl);
    extra->setContentsMargins(8,0,0,0);extra->setSpacing(2);
    auto *extraLabel=new QLabel("背景流量");
    extraBackground=new QDoubleSpinBox;extraBackground->setObjectName("extraBackground");extraBackground->setRange(0,10000);
    extraBackground->setDecimals(1);extraBackground->setSingleStep(10);extraBackground->setSuffix(" Mbps");
    extraBackground->setSpecialValueText("关闭");extraLabel->setBuddy(extraBackground);
    extraBackground->setToolTip("0 为论文参考配置。正值以 1000 B UDP 负载叠加同向恒定背景，按链路层 Mbps 计量。");
    auto *extraRow=new QHBoxLayout;extraRow->addWidget(extraLabel);extraRow->addWidget(extraBackground);extraRow->addStretch();extra->addLayout(extraRow);
    auto *options=new QVBoxLayout;options->setSpacing(3);options->addWidget(backgroundControl);
    offsetControl=new QWidget;auto *offsetLine=new QHBoxLayout(offsetControl);
    offsetLine->setContentsMargins(8,0,0,0);pathOffset=new QComboBox;pathOffset->setObjectName("pathOffset");
    pathOffset->setAccessibleName("轨迹起点");auto *offsetLabel=new QLabel("轨迹起点");
    offsetLabel->setBuddy(pathOffset);offsetLine->addWidget(offsetLabel);offsetLine->addWidget(pathOffset);offsetLine->addStretch();
    options->addWidget(offsetControl);
    waitControl=new QWidget;auto *waitRow=new QHBoxLayout(waitControl);waitRow->setContentsMargins(8,0,0,0);
    waitMode=new QComboBox;waitMode->setObjectName("waitMode");
    waitMode->addItem("自适应探测","adaptive_probe");
    waitMode->addItem("原自适应等待","adaptive");
    waitMode->addItem("低完整度续等","adaptive_low");
    waitMode->addItem("等至接收上限","hold_to_deadline");
    waitMode->setToolTip("自适应探测依据实际恢复进度调整软截止，最迟不超过场景硬截止。");
    grace=new QSpinBox;grace->setObjectName("receiveGrace");grace->setRange(0,50);grace->setSuffix(" ms");
    grace->setToolTip("选择等至接收上限后可延长 0–50 ms。0 表示等至原业务截止。");
    graceLabel=new QLabel("宽限");costLabel=new QLabel("等待代价 λ");
    waitCost=new QComboBox;waitCost->setObjectName("waitCost");
    for(double cost:{.0005,.00075,.001,.0015,.002}) {
        QString label=QString::number(cost);
        if(cost==.0005)label+=" · 更愿续等";
        else if(cost==.001)label+=" · 论文默认";
        waitCost->addItem(label,cost);
    }
    waitCost->setToolTip("每毫秒等待代价。较小的 λ 降低续等所需的预期恢复收益。");
    auto *waitLabel=new QLabel("接收策略");waitLabel->setBuddy(waitMode);
    waitRow->addWidget(waitLabel);waitRow->addWidget(waitMode);
    waitRow->addWidget(costLabel);waitRow->addWidget(waitCost);waitRow->addWidget(graceLabel);waitRow->addWidget(grace);
    options->addWidget(waitControl);parameters->addLayout(options);form->addLayout(parameters);
    auto *panes=new QSplitter;primary=new RunPanel;secondary=new RunPanel;
    primary->media->angleChanged=[this](double angle){secondary->media->setAngle(angle);};
    secondary->media->angleChanged=[this](double angle){primary->media->setAngle(angle);};
    primary->timeline->onSeek=[this](qint64 n){stopPlayback();seek(n);};
    secondary->timeline->onSeek=[this](qint64 n){if(alignment->currentIndex()==0){stopPlayback();seek(n);}};
    panes->addWidget(primary);panes->addWidget(secondary);secondary->hide();
    resultViews=new QStackedWidget;
    resultViews->setSizePolicy(QSizePolicy::Preferred,QSizePolicy::Ignored);
    resultViews->addWidget(panes);column->addWidget(resultViews,1);
    liveMonitor=new QWidget;liveMonitor->setObjectName("liveMonitor");
    auto *liveLayout=new QVBoxLayout(liveMonitor);liveLayout->setContentsMargins(0,0,0,0);
    liveStatus=new QLabel;liveStatus->setObjectName("liveStatus");liveStatus->setWordWrap(true);
    liveLayout->addWidget(liveStatus);
    auto *livePanes=new QSplitter(Qt::Horizontal);
    liveMedia=new MediaView;liveMedia->setObjectName("liveMedia");
    liveTrends=new FrameTrendView;liveTrends->setObjectName("liveTrends");
    auto *liveMetrics=new QWidget;
    auto *liveMetricsLayout=new QVBoxLayout(liveMetrics);
    liveMetricsLayout->setContentsMargins(0,0,0,0);liveMetricsLayout->setSpacing(4);
    liveNetwork=new NetworkActivityView;liveNetwork->setObjectName("liveNetwork");
    liveMetricsLayout->addWidget(liveNetwork);liveMetricsLayout->addWidget(liveTrends,1);
    livePanes->addWidget(liveMedia);livePanes->addWidget(liveMetrics);
    livePanes->setStretchFactor(0,1);livePanes->setStretchFactor(1,1);
    livePanes->setChildrenCollapsible(false);
    livePanes->setSizes({600,600});
    liveLayout->addWidget(livePanes,1);resultViews->addWidget(liveMonitor);
    playbackControls=new QWidget;
    auto *bar=new QHBoxLayout(playbackControls);bar->setContentsMargins(0,0,0,0);
    play=new QPushButton("播放");play->setObjectName("play");play->setEnabled(false);
    speed=new QComboBox;for(double d:{.1,.25,.5,1.,2.,4.})speed->addItem(QString::number(d)+"×",d);
    speed->setCurrentIndex(3);timeRead=new QLabel("0.000 ms"); timeRead->setMinimumWidth(95);
    slider=new QSlider(Qt::Horizontal);slider->setRange(0,1000000);slider->setEnabled(false);
    frame=new QComboBox;frame->setMinimumContentsLength(19);frame->setToolTip("定位到主归档该发送帧的接收关闭时刻");
    alignment=new QComboBox;alignment->addItems({"同一仿真时刻","同一源帧"});alignment->hide();
    connect(alignment,&QComboBox::currentIndexChanged,this,[&]{seek(position);});
    bar->addWidget(alignment);bar->addWidget(play);bar->addWidget(speed);bar->addWidget(slider,1);bar->addWidget(timeRead);bar->addWidget(frame);
    column->addWidget(playbackControls);status=new QLabel("就绪");status->setObjectName("status");status->setWordWrap(true);column->addWidget(status);
    setStyleSheet(cupertinoStyle());
    worker=createWorker();
    progress.setInterval(100);connect(&progress,&QTimer::timeout,this,&Workbench::refreshStatus);
    playback.setInterval(16);connect(&playback,&QTimer::timeout,this,[&]{
        qint64 delta=playClock.nsecsElapsed();playClock.restart();
        seek(std::min(end,position+qRound64(delta*speed->currentData().toDouble())));
        if(position>=end)stopPlayback();
    });
    connect(play,&QPushButton::clicked,this,[&]{
        if(playback.isActive())stopPlayback();else if(end>0){if(position>=end)seek(0);playClock.restart();playback.start();play->setText("暂停");}
    });
    connect(slider,&QSlider::valueChanged,this,[&](int v){seek(qRound64(v*1.e-6*end));});
    connect(frame,&QComboBox::activated,this,[&](int n){stopPlayback();seek(frame->itemData(n).toLongLong());});
    for(auto *panel:{primary,secondary}) {
        panel->trends->onSeek=[this,panel](qint64 sourceId,qint64 timeNs){seekFrame(panel,sourceId,timeNs,true);};
        connect(panel->tabs,&QTabWidget::currentChanged,this,[this,panel](int index){
            auto* other=panel==primary?secondary:primary;
            if(secondary->isHidden() || other->tabs->currentIndex()==index ||
               (panel->tabs->currentWidget()!=panel->trends->parentWidget() &&
                other->tabs->currentWidget()!=other->trends->parentWidget()))return;
            other->tabs->setCurrentIndex(index);
        });
        connect(panel->frameTable,&QTableWidget::cellClicked,this,[this,panel](int row,int){
            if(!panel->archive || row<0 || row>=panel->archive->frames.size())return;
            const auto& selected=panel->archive->frames[row];
            const auto time=(selected["first_display_ns"].isDouble()?selected["first_display_ns"]:selected["frame_closed_ns"]).toInteger();
            seekFrame(panel,selected["source_frame_id"].toInteger(),time);
        });
    }
    connect(business,&QComboBox::currentIndexChanged,this,[this]{
        resetForInputSelection();
        scanScenarios();
    });
    connect(scenario,&QComboBox::currentIndexChanged,this,[this](int index){
        resetForInputSelection();
        selectProfile(index);
    });
    connect(environment,&QComboBox::currentIndexChanged,this,&Workbench::selectEnvironment);
    connect(environment,&QComboBox::activated,this,[this](int row){if(row==0)replayChoice={};});
    connect(pathOffset,&QComboBox::currentIndexChanged,this,&Workbench::refreshProfile);
    connect(extraBackground,&QDoubleSpinBox::valueChanged,this,&Workbench::refreshProfile);
    connect(waitMode,&QComboBox::currentIndexChanged,this,&Workbench::updateWaitControls);
    connect(startButton,&QPushButton::clicked,this,&Workbench::start);
    connect(cancelButton,&QPushButton::clicked,this,&Workbench::cancel);
    connect(load,&QPushButton::clicked,this,[&]{chooseArchive(false);});
    connect(compare,&QPushButton::clicked,this,[&]{chooseArchive(true);});
    connect(browse,&QPushButton::clicked,this,[&]{
        auto path=QFileDialog::getOpenFileName(this,"选择场景",root+"/configs","JSON (*.json)");if(!path.isEmpty())setScenario(path);
    });
    scanScenarios();
}
void Workbench::scanScenarios() {
    QSignalBlocker block(scenario);
    try {
        scenario->clear();
        for(const auto& entry:scenarioChoices(root,business->currentData().toString())){
            scenario->addItem(entry.label,entry.path);
            auto i=scenario->count()-1;
            scenario->setItemData(i,entry.paper,Qt::UserRole+1);
            scenario->setItemData(i,entry.group,Qt::UserRole+2);
            scenario->setItemData(i,entry.path,Qt::ToolTipRole);
        }
    }catch(const std::exception& e){report(QString::fromUtf8(e.what()));}
    if(scenario->count()){
        scenario->setCurrentIndex(0);
        selectProfile(0);
    }else {
        profileRoute->hide();profileInfo->clear();
        profileDetails->setPlainText("当前预设未准备。可以载入已有场景或打开运行归档。");
        backgroundControl->hide();waitControl->hide();
        updateRunControls();
    }
}
void Workbench::selectEnvironment() {
    replayChoice={};
    const auto entry=environment->currentData(Qt::UserRole+1).toJsonObject();
    const auto steps=entry["step_ms"].toArray();
    {
        QSignalBlocker block(pathOffset);pathOffset->clear();
        pathOffset->addItem("从头",0);
        for(qsizetype i=0;i<steps.size();++i){
            const qint64 offset=std::max<qint64>(0,steps[i].toInteger()-100);
            pathOffset->addItem(QString("%1前 · %2 ms").arg(i==0?"降容":"升容").arg(offset),offset);
        }
    }
    offsetControl->setVisible(!steps.isEmpty());
    backgroundControl->setVisible(environment->currentIndex()==0 && scenario->currentData(Qt::UserRole+1).toBool());
    refreshProfile();
}
void Workbench::updateWaitControls() {
    const bool hold=waitMode->currentData()=="hold_to_deadline";
    grace->setEnabled(hold);grace->setVisible(hold);graceLabel->setVisible(hold);
    costLabel->setVisible(!hold);waitCost->setVisible(!hold);
    if(!hold){grace->setMinimum(0);grace->setSpecialValueText({});grace->setValue(0);}
}
void Workbench::selectProfile(int n) {
    if(n<0)return;
    {QSignalBlocker blocker(extraBackground);extraBackground->setValue(0);}
    try{
        auto cfg=readObject(scenario->currentData().toString());
        if(!replayChoice.id.isEmpty()){
            const auto next=replayChoice;
            replayChoice={};
            if(QFileInfo(scenario->currentData().toString()).fileName()!="worker-scenario.json"){
                environment->setCurrentIndex(environment->findData(next.id));
                const int row=pathOffset->findData(next.offsetMs);
                if(row>=0)pathOffset->setCurrentIndex(row);
            }
        }
        policy->setCurrentIndex(policy->findData(cfg["comparison"].toString()));
        waitControl->setVisible(cfg["business"]=="vobree_uplink");
        selectedWait=cfg["receiver_wait"].toObject();
        const QString mode=selectedWait["mode"].toString("adaptive");
        const double cost=selectedWait["cost_per_ms"].toDouble(.001);
        if(waitCost->count()>5)waitCost->removeItem(5);
        if(waitCost->findData(cost)<0)waitCost->addItem(QString::number(cost,'g',15)+" · 原配置",cost);
        waitCost->setCurrentIndex(waitCost->findData(cost));
        {QSignalBlocker block(waitMode);waitMode->setCurrentIndex(waitMode->findData(mode));}
        const qint64 savedNs=selectedWait["extra_ns"].toInteger();
        const bool subMillisecond=savedNs%1000000!=0;
        // -1 keeps the frozen nanosecond value until the user chooses an integer override.
        grace->setMinimum(subMillisecond?-1:0);
        grace->setSpecialValueText(subMillisecond?QString("%1 ms（原配置）").arg(savedNs/1.e6,0,'f',6):QString());
        grace->setValue(subMillisecond?-1:int(savedNs/1000000));
        updateWaitControls();
        // Keep the selected path and its clock when comparing H.264 against H.265.
        backgroundControl->setVisible(environment->currentIndex()==0 && scenario->currentData(Qt::UserRole+1).toBool());
        offsetControl->setVisible(!environment->currentData(Qt::UserRole+1).toJsonObject()["step_ms"].toArray().isEmpty());
        refreshProfile();
        updateRunControls();
    }catch(const std::exception& e){report(QString::fromUtf8(e.what()));}
}
void Workbench::refreshProfile() {
    if(scenario->currentIndex()<0)return;
    try{
        QFileInfo selected(scenario->currentData().toString());
        auto cfg=readObject(selected.absoluteFilePath());
        bool overlay=environment->currentIndex()==0 && scenario->currentData(Qt::UserRole+1).toBool() && extraBackground->value()>0;
        if(overlay)cfg=withBackground(cfg,extraBackground->value());
        auto inputRoot=selected.fileName()=="worker-scenario.json"?selected.absoluteDir():QDir(root);
        auto media=readObject(inputRoot.filePath(cfg["media_manifest"].toObject()["path"].toString()));
        const bool archived=selected.fileName()=="worker-scenario.json";
        const auto builtIn=paperReference(root,cfg["network"].toObject());
        QString preset=archived?"冻结网络":"场景预设";
        if(!builtIn.isEmpty())preset+=" · "+builtIn["label"].toString();
        environment->setItemText(0,preset);
        environment->setToolTip(environment->currentText());
        scenario->setToolTip(scenario->currentText());
        bool down=cfg["business"]=="webrtc_stereo_downlink";
        auto networkInput=inputRoot;
        if(environment->currentIndex()>0){
            const auto entry=environment->currentData(Qt::UserRole+1).toJsonObject();
            const QDir dir(root+"/configs/vobree/environments");
            auto templateNet=readObject(dir.filePath(entry["scenario"].toString()))["network"].toObject();
            if(down){
                const auto up=templateNet.value("uplink");templateNet["uplink"]=templateNet.value("downlink");
                templateNet["downlink"]=up;templateNet["bottleneck_direction"]="downlink";
            }
            cfg["network"]=templateNet;cfg["path_offset_ms"]=pathOffset->currentData().toLongLong();
            networkInput=QDir(root);
        }
        auto net=cfg["network"].toObject();
        QString codec=media["codec"].toString();
        if(codec=="octree")codec="Octree";
        if(codec=="h264")codec="H.264";
        if(codec=="h265")codec="H.265";
        if(down)codec+=QString(" %1 × %2").arg(media["encoded_width_px"].toInteger()).arg(media["encoded_height_px"].toInteger());
        const auto frames=media["frames"].toArray().size();
        profileRoute->setDownlink(down);
        profileRoute->show();
        profileInfo->setText(QString("%1 · %2 帧").arg(codec).arg(frames));
        QString origin=overlay?"额外背景竞争压力测试":scenario->currentData(Qt::UserRole+2).toString();
        auto reference=paperReference(root,net);
        if(!reference.isEmpty())
            origin=(net["background"].toObject()["mode"]=="none" ? QString("论文参考工况") : QString("额外背景竞争压力测试"))+
                " · "+reference["id"].toString()+(archived?"（归档）":"");
        else if(archived && net["background"].toObject()["mode"]!="none")origin="额外背景竞争压力测试（归档）";
        if(origin.isEmpty())origin="外部场景";
        if(down && !reference.isEmpty())origin+=" · 下行镜像";
        auto descriptor=describeNetwork(cfg,networkInput);
        if(!reference["step_ms"].toArray().isEmpty()){
            QStringList steps;
            for(auto step:reference["step_ms"].toArray())steps.append(QString::number(step.toDouble()));
            descriptor+="    轨迹阶跃 "+steps.join(" / ")+" ms";
        }
        const auto provenance=media["provenance"].toString();
        if(down && provenance=="measured_trace")codec+=" · 实测逐帧字节";
        if(down && provenance=="synthetic_trace")codec+=" · 合成轨迹";
        profileDetails->setPlainText(QString("%1\n%2 · %3 帧\n\n%4").arg(origin,codec)
            .arg(frames).arg(descriptor.replace("    ","\n")));
    }catch(const std::exception& e){
        profileRoute->hide();
        profileInfo->setText("参数不可用");
        profileDetails->setPlainText(QString::fromUtf8(e.what()));
    }

}
void Workbench::setScenario(const QString& path) {
    try{
        auto s=readObject(path);int b=business->findData(s["business"].toString());
        if(b<0 || !s.contains("network"))throw std::runtime_error("文件不是支持的业务场景");
        if(path!=scenario->currentData().toString())resetForInputSelection();
        const QScopedValueRollback<bool> applying(applyingScenario,true);
        replayChoice={};
        business->setCurrentIndex(b);
        // Loading a specific file or archive restores that file's exact network and clock.
        environment->setCurrentIndex(0);
        int i=scenario->findData(path);
        if(i<0){
            const bool frozen=QFileInfo(path).fileName()=="worker-scenario.json";
            const bool paper=!frozen && s["business"]=="vobree_uplink" &&
                !paperReference(root,s["network"].toObject()).isEmpty();
            const QString kind=frozen?"归档冻结工况":(paper?"论文参考工况":"外部场景");
            QSignalBlocker block(scenario);
            scenario->addItem(kind+"  /  "+s["scenario_id"].toString(),path);i=scenario->count()-1;
            scenario->setItemData(i,paper,Qt::UserRole+1);
            scenario->setItemData(i,kind,Qt::UserRole+2);scenario->setItemData(i,path,Qt::ToolTipRole);
        }
        if(scenario->currentIndex()==i)selectProfile(i);else scenario->setCurrentIndex(i);
    }catch(const std::exception& e){report(QString::fromUtf8(e.what()));}
}
void Workbench::report(const QString& msg) {
    foregroundStatus=msg;
    QString text=msg;
    if(!backgroundArchives.isEmpty())text+=QString("   ·   后台归档 %1 项").arg(backgroundArchives.size());
    if(!archiveWarning.isEmpty())text+="   ·   "+archiveWarning;
    status->setText(text);
}
QProcess* Workbench::createWorker() {
    auto *process=new QProcess(this);
    process->setWorkingDirectory(root);
    connect(process,&QProcess::readyReadStandardOutput,this,[this,process]{
        process->readAllStandardOutput();
        if(process==worker)refreshStatus();
    });
    connect(process,&QProcess::finished,this,[this,process](int code,QProcess::ExitStatus exitStatus){
        if(process==worker){finishWorker();return;}
        const auto id=backgroundArchives.take(process);
        if(exitStatus!=QProcess::NormalExit || (code!=0 && code!=2))archiveWarning="后台归档失败  "+id;
        process->deleteLater();
        report(foregroundStatus);
        finishShutdownIfIdle();
    });
    connect(process,&QProcess::errorOccurred,this,[this,process](QProcess::ProcessError error){
        if(error!=QProcess::FailedToStart || process!=worker)return;
        progress.stop();
        report("启动失败  "+process->errorString());
        updateRunControls();
        finishShutdownIfIdle();
    });
    return process;
}
void Workbench::updateRunControls() {
    const bool busy=worker->state()!=QProcess::NotRunning;
    const bool allowStart=!closing && (!busy || archiving);
    startButton->setEnabled(allowStart && scenario->currentIndex()>=0);
    liveEnabled->setEnabled(allowStart);
    cancelButton->setEnabled(!closing && busy && !cancelWanted);
}
QString Workbench::resultPath() const {return root+"/runs/"+activeId+"/result.json";}
void Workbench::showLiveMonitor(bool visible) {
    watchingLive=visible;
    resultViews->setCurrentIndex(visible?1:0);
    playbackControls->setVisible(!visible);
    if(!visible){liveMedia->bind(nullptr);liveNetwork->bind(nullptr);liveRun.reset();}
}
void Workbench::resetForInputSelection() {
    if(applyingScenario)return;
    clearResultViews();
    if(worker->state()==QProcess::NotRunning)report("就绪");
}
void Workbench::clearResultViews() {
    // A verification callback or a completed worker can only publish to the current selection.
    ++primaryTicket;
    ++secondaryTicket;
    stopPlayback();
    showLiveMonitor(false);
    openingLive=liveReadFailed=false;
    liveTrends->bind(Archive{});
    liveStatus->clear();
    secondary->hide();
    primary->clear();
    secondary->clear();
    end=0;
    seek(0);
    alignment->hide();
    alignment->setCurrentIndex(0);
    frame->clear();
    slider->setEnabled(false);
    play->setEnabled(false);
}
void Workbench::start() {
    if(closing || scenario->currentIndex()<0 || (worker->state()!=QProcess::NotRunning && !archiving))return;
    QString input=scenario->currentData().toString();
    if(environment->currentIndex()==0 && scenario->currentData(Qt::UserRole+1).toBool() && extraBackground->value()>0) {
        try{
            auto cfg=withBackground(readObject(input),extraBackground->value());
            editedScenario=std::make_unique<QTemporaryDir>(root+"/build/desktop-qt6/pressure-XXXXXX");
            if(!editedScenario->isValid())throw std::runtime_error("无法创建运行配置");
            input=editedScenario->filePath("scenario.json");
            QSaveFile file(input);auto bytes=QJsonDocument(cfg).toJson();
            if(!file.open(QIODevice::WriteOnly) || file.write(bytes)!=bytes.size() || !file.commit())
                throw std::runtime_error("无法冻结额外背景配置");
        }catch(const std::exception& e){report(QString::fromUtf8(e.what()));return;}
    }
    if(worker->state()!=QProcess::NotRunning){
        // This runner now owns only the previous archive, in its own output directory.
        backgroundArchives.insert(worker,activeId);
        worker=createWorker();
    }
    archiving=false;
    activeId="qt-"+QDateTime::currentDateTime().toString("yyyyMMdd-HHmmss")+"-"+QUuid::createUuid().toString(QUuid::Id128).left(8);
    clearResultViews();
    launchedTicket=primaryTicket;
    showLiveMonitor(liveEnabled->isChecked());
    if(watchingLive)liveStatus->setText("实时监看 · 等待首个仿真事件");
    cancelWanted=cancelSent=false;
    worker->setProgram(python);
    QStringList opts{"-B",root+"/runner/run.py","start","--compact","--scenario",input,
        "--run-id",activeId,"--comparison",policy->currentData().toString()};
    if(watchingLive)opts<<"--live";
    launchedChoice=replayChoice;
    if(environment->currentIndex()>0){
        launchedChoice={environment->currentData().toString(),pathOffset->currentData().toLongLong()};
        opts<<"--environment"<<environment->currentData().toString();
        if(pathOffset->currentData().toLongLong()>0)
            opts<<"--path-offset-ms"<<pathOffset->currentData().toString();
    }
    if(business->currentData()=="vobree_uplink") {
        const QString mode=waitMode->currentData().toString();
        const bool modeChanged=mode!=selectedWait["mode"].toString("adaptive");
        if(modeChanged)opts<<"--wait-mode"<<mode;
        if(mode=="hold_to_deadline" && grace->value()>=0 &&
            (modeChanged || qint64(grace->value())*1000000!=selectedWait["extra_ns"].toInteger()))
            opts<<"--receive-grace-ms"<<QString::number(grace->value());
        const double cost=waitCost->currentData().toDouble();
        if(mode!="hold_to_deadline" && (modeChanged || cost!=selectedWait["cost_per_ms"].toDouble(.001)))
            opts<<"--wait-cost-per-ms"<<QString::number(cost,'g',15);
    }
    worker->setArguments(opts);
    progress.setInterval(watchingLive?45:100);
    report("正在启动  "+activeId);progress.start();worker->start();
    updateRunControls();
}
void Workbench::refreshLive() {
    if(!watchingLive || liveReadFailed || closing)return;
    auto failed=[this](const QString& reason){
        liveReadFailed=true;
        liveStatus->setText("实时监看暂停 · "+reason);
    };
    if(!liveRun){
        const auto path=root+"/runs/"+activeId+"/live-inputs.json";
        if(openingLive || !QFileInfo::exists(path))return;
        openingLive=true;
        const auto id=activeId;
        using LoadResult=QPair<std::shared_ptr<LiveArchive>,QString>;
        auto *load=new QFutureWatcher<LoadResult>(this);
        connect(load,&QFutureWatcher<LoadResult>::finished,this,[this,load,id,failed]{
            auto result=load->result();load->deleteLater();
            if(id!=activeId || !watchingLive || closing)return;
            openingLive=false;
            if(!result.first){failed(result.second);return;}
            if(result.first->archive().id!=id){failed("运行编号不符合预期");return;}
            liveRun=std::move(result.first);
            liveMedia->bind(&liveRun->archive());
            liveNetwork->bind(&liveRun->archive(),true);
            refreshLive();
        });
        load->setFuture(QtConcurrent::run([path]() -> LoadResult {
            try{return {std::make_shared<LiveArchive>(LiveArchive::load(path)),{}};}
            catch(const std::exception& e){return {nullptr,QString::fromUtf8(e.what())};}
        }));
        return;
    }
    try{
        const bool mediaChanged=liveRun->poll();
        const auto& a=liveRun->archive();
        const auto stamp=liveRun->timeNs();
        const bool networkChanged=liveRun->pollNetwork();
        if(mediaChanged || networkChanged)liveNetwork->seek(stamp,liveRun->networkUnavailable());
        if(!mediaChanged)return;
        const auto decoded=liveRun->display();
        liveMedia->showState(decoded);
        liveTrends->bind(a);
        const auto visibleDuration=std::min<qint64>(3'000'000'000,a.endNs);
        liveTrends->setComparisonScale(std::max(visibleDuration,stamp),0);
        liveTrends->seek(stamp);
        liveStatus->setText(QString("实时监看   ·   仿真时钟 %1 s   ·   已关闭 %2 帧%3")
            .arg(stamp/1.e9,0,'f',3).arg(a.frames.size())
            .arg(decoded.source<0?QString():QString("   ·   当前源帧 %1").arg(decoded.source)));
        emit liveFrameUpdated(stamp,int(a.frames.size()));
    }catch(const std::exception& e){failed(QString::fromUtf8(e.what()));}
}
void Workbench::refreshStatus() {
    auto path=root+"/runs/"+activeId+"/status.json";
    if(!QFileInfo::exists(path))return;
    try{
        auto o=readObject(path);QString state=o["state"].toString();
        if(state=="running" && o["phase"]=="archiving")archiving=true;
        updateRunControls();
        static const QHash<QString,QString> labels{{"starting","启动中"},{"running","运行中"},
            {"completed","仿真完成"},{"failed","运行失败"},{"cancelled","已取消"}};
        const auto label=(archiving && state=="running")?QString("归档整理中"):labels.value(state,state);
        report(QString("%1   ·   %2   %3").arg(activeId,label,o["detail"].toString()));
        refreshLive();
        if(cancelWanted && !cancelSent && (state=="starting"||state=="running")){
            // The CLI uses the same per-run marker. Retry on a transient write error.
            QFile request(QFileInfo(path).dir().filePath("cancel.request"));
            cancelSent=request.exists() || request.open(QIODevice::WriteOnly|QIODevice::NewOnly);
            if(!cancelSent)report("取消请求等待重试  "+request.errorString());
        }
    }catch(const std::exception& e){report(QString::fromUtf8(e.what()));}
}
void Workbench::cancel() {cancelWanted=true;cancelButton->setEnabled(false);report("正在请求取消  "+activeId);refreshStatus();}
void Workbench::finishWorker() {
    progress.stop();
    archiving=false;
    updateRunControls();
    refreshStatus();
    QString state="failed";
    try{auto result=readObject(resultPath());state=result["status"].toString();
        if(!closing && launchedTicket!=primaryTicket)report("就绪");
        else if(state=="completed" && !closing)verifyAndOpen(resultPath(),false,launchedChoice);
        else report(activeId+"   ·   "+state+"   "+result["failure_reason"].toString());
    }catch(const std::exception& e){report(QString::fromUtf8(e.what())+"   "+QString::fromUtf8(worker->readAllStandardError()).right(320));}
    finishShutdownIfIdle();
    emit workerEnded(state);
}
void Workbench::chooseArchive(bool compare) {
    auto *picker=new QFileDialog(this,"选择结果索引",root+"/runs","结果索引 (result.json);;JSON (*.json)");
    picker->setOption(QFileDialog::DontUseNativeDialog);
    picker->setFileMode(QFileDialog::ExistingFile);
    picker->setAttribute(Qt::WA_DeleteOnClose);
    connect(picker,&QFileDialog::fileSelected,this,[this,compare](const QString& path){openArchive(path,compare);});
    picker->open();
}
void Workbench::openArchive(const QString& path,bool compare) {
    if(watchingLive && worker->state()!=QProcess::NotRunning && !archiving){report("实时运行结束后可切换至其他归档");return;}
    verifyAndOpen(path,compare,{});
}
void Workbench::verifyAndOpen(const QString& path,bool compare,ChosenPath nextChoice) {
    auto ticket=compare?++secondaryTicket:++primaryTicket;
    report("正在校验归档  "+QFileInfo(path).dir().dirName());
    auto *p=new QProcess(this);p->setWorkingDirectory(root);
    connect(p,&QProcess::finished,this,[this,p,ticket,path,compare,nextChoice](int exitCode,QProcess::ExitStatus){
        p->deleteLater();if(closing || ticket!=(compare?secondaryTicket:primaryTicket))return;
        if(exitCode){report("归档校验失败  "+QString::fromUtf8(p->readAllStandardError()).trimmed());return;}
        using LoadResult=QPair<std::optional<Archive>,QString>;
        auto *load=new QFutureWatcher<LoadResult>(this);
        connect(load,&QFutureWatcher<LoadResult>::finished,this,[this,load,ticket,compare,nextChoice]{
            auto result=load->result();load->deleteLater();
            if(closing || ticket!=(compare?secondaryTicket:primaryTicket))return;
            if(!result.first){report(result.second);return;}
            try{
                setLoaded(std::move(*result.first),compare);
                if(!compare)replayChoice=nextChoice;
                emit archiveOpened(compare);
            }catch(const std::exception& e){report(QString::fromUtf8(e.what()));}
        });
        load->setFuture(QtConcurrent::run([path]() -> LoadResult {
            try{return {Archive::load(path),{}};}
            catch(const std::exception& e){return {std::nullopt,QString::fromUtf8(e.what())};}
        }));
    });
    connect(p,&QProcess::errorOccurred,this,[this,p,ticket,compare](QProcess::ProcessError e){
        if(e!=QProcess::FailedToStart)return;
        p->deleteLater();
        if(!closing && ticket==(compare?secondaryTicket:primaryTicket))
            report("归档校验进程无法启动  "+p->errorString());
    });
    p->start(python,{"-B",root+"/runner/run.py","verify","--playback",path});
}
void Workbench::setLoaded(Archive a,bool compare) {
    stopPlayback();
    if(!a.summary["network_condition"].isObject())
        a.summary["network_condition"]=archiveNetworkCondition(root,a.scenario);
    if(compare && primary->archive) {
        if(primary->archive->asset!=a.asset || primary->archive->business!=a.business)
            throw std::runtime_error("同刻对照要求两份归档使用同一业务和素材");
        secondary->bind(std::move(a));secondary->show();alignment->show();
        const auto duration=std::max(primary->trends->durationNs(),secondary->trends->durationNs());
        const auto latency=std::max(primary->trends->latencyCeilingMs(),secondary->trends->latencyCeilingMs());
        primary->trends->setComparisonScale(duration,latency);
        secondary->trends->setComparisonScale(duration,latency);
        if(primary->tabs->currentWidget()==primary->trends->parentWidget() ||
           secondary->tabs->currentWidget()==secondary->trends->parentWidget())
            secondary->tabs->setCurrentIndex(primary->tabs->currentIndex());
        primary->media->setAngle(0);secondary->media->setAngle(0);
        auto *split=qobject_cast<QSplitter*>(primary->parentWidget());
        split->setSizes({width()/2,width()/2});
        end=std::min(primary->archive->endNs,secondary->archive->endNs);
    }else{
        const QScopedValueRollback<bool> applying(applyingScenario,true);
        setScenario(a.launchScenario);
        const auto policyRow=policy->findData(a.comparison);if(policyRow>=0)policy->setCurrentIndex(policyRow);
        secondary->hide();secondary->clear();alignment->hide();++secondaryTicket;
        primary->bind(std::move(a));end=primary->archive->endNs;position=0;
        frame->clear();for(auto f:primary->archive->frames)
            frame->addItem(QString("发送帧 %1 · 源 %2").arg(f["tx_frame_id"].toInteger()).arg(f["source_frame_id"].toInteger()),
                           (f["first_display_ns"].isDouble()?f["first_display_ns"]:f["frame_closed_ns"]).toInteger());
    }
    showLiveMonitor(false);
    slider->setEnabled(true);play->setEnabled(true);seek(std::min(position,end));
    report("已校验  "+primary->archive->id+(secondary->isHidden()?"":"   /   "+secondary->archive->id));
}
void Workbench::seekFrame(RunPanel *panel,qint64 sourceId,qint64 timeNs,bool atClose) {
    if(panel==secondary && alignment->currentIndex()==1) {
        const auto& frames=primary->archive->frames;
        const auto match=std::find_if(frames.cbegin(),frames.cend(),
            [sourceId](const auto& row){return row["source_frame_id"].toInteger(-1)==sourceId;});
        if(match==frames.cend())return;
        const auto display=(*match)["first_display_ns"];
        timeNs=(!atClose && display.isDouble()?display:(*match)["frame_closed_ns"]).toInteger();
    }
    stopPlayback();
    seekPlayback(timeNs,atClose?std::optional{sourceId}:std::nullopt);
}
void Workbench::seek(qint64 t) {
    seekPlayback(t);
}
void Workbench::seekPlayback(qint64 t,std::optional<qint64> closedSource) {
    position=std::clamp<qint64>(t,0,end);QSignalBlocker block(slider);
    slider->setValue(end?qRound64(1000000.*position/end):0);timeRead->setText(ms(position)+" ms");
    primary->seek(position);
    if(!primary->archive)return;
    auto state=primary->media->current();
    for(int i=0;i<primary->archive->frames.size();++i)
        if(primary->archive->frames[i]["tx_frame_id"].toInteger()==state.tx){frame->setCurrentIndex(i);break;}
    if(!secondary->isHidden()){
        qint64 paired=position;
        const auto sourceId=closedSource.value_or(state.source);
        if(alignment->currentIndex()==1 && sourceId>=0) {
            auto it=std::find_if(secondary->archive->frames.begin(),secondary->archive->frames.end(),
                [sourceId](const auto& f){return f["source_frame_id"].toInteger()==sourceId;});
            if(it!=secondary->archive->frames.end()) {
                const auto display=(*it)["first_display_ns"];
                paired=(!closedSource && display.isDouble()?display:(*it)["frame_closed_ns"]).toInteger();
            }
        }
        secondary->seek(paired);
        if(alignment->currentIndex()==1)secondary->state->setText(secondary->state->text()+"   ·   对照时刻 "+ms(paired)+" ms");
    }
}
void Workbench::exportMetrics() {
    if(watchingLive){report("归档校验完成后可导出指标");return;}
    if(!primary->archive){report("请先打开运行归档");return;}
    auto path=QFileDialog::getSaveFileName(this,"导出本次对照指标",root+"/runs/metrics.json","JSON (*.json)");
    if(path.isEmpty())return;
    QJsonArray runs;
    for(auto *panel:{primary,secondary})if(panel->archive && !panel->isHidden()) {
        auto& a=*panel->archive;QJsonArray queue;for(auto row:a.queues)queue.append(row);
        runs.append(QJsonObject{{"summary",a.summary},{"queue_stats",queue},{"source_archive",a.directory}});
    }
    QJsonObject definitions{{"receiver_ip_throughput_mbps","统计窗内接收的媒体 IP 字节，含重传与修复，十进制 Mbps。"},
        {"on_time_source_goodput_mbps","统计窗内按期交付的唯一源字节，十进制 Mbps。"},
        {"on_time_new_display_pct","生成窗内按各自截止首次显示的双目 AU 百分比。"},
        {"region_recovery_pct","生成窗内各帧相应区域按期恢复率的等权平均值。"},
        {"dequeued_wire_bytes","相应业务方向、队列和流类实际出队的链路层字节。"},
        {"mean_wait_ms","统计窗内出队报文的完整入队至出队平均等待，毫秒。"}};
    QSaveFile file(path);if(!file.open(QIODevice::WriteOnly)){report(file.errorString());return;}
    auto data=QJsonDocument(QJsonObject{{"schema_version","1.0"},{"runs",runs},{"definitions",definitions}}).toJson();
    if(file.write(data)!=data.size() || !file.commit()){report("导出失败  "+file.errorString());return;}
    report("已导出  "+path);
}
void Workbench::stopPlayback(){playback.stop();play->setText("播放");}
void Workbench::finishShutdownIfIdle() {
    if(!closing || shutdownSignaled || worker->state()!=QProcess::NotRunning || !backgroundArchives.isEmpty())return;
    shutdownSignaled=true;
    emit shutdownReady();
}
void Workbench::closeEvent(QCloseEvent *e) {
    QMainWindow::closeEvent(e);
    if(closing || !e->isAccepted())return;
    closing=true;
    stopPlayback();
    if(worker->state()!=QProcess::NotRunning && !archiving)cancel();
    finishShutdownIfIdle();
}
