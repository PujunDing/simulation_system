#include "frame_trends.h"

#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <algorithm>
#include <cmath>

namespace {
const QColor surface("#F7F8FA");
const QColor grid("#DEE3EB");
const QColor ink("#1D1D1F");
const QColor muted("#5C6270");
const QColor blue("#0068D9");
const QColor green("#087E65");
const QColor amber("#A45D09");

QString valueText(const std::optional<double>& value,const QString& unit) {
    return value ? QString::number(*value,'f',1)+unit : QStringLiteral("—");
}

double niceCeiling(double peak) {
    peak=std::max(peak,4.0);
    const auto magnitude=std::pow(10.,std::floor(std::log10(peak)));
    for(double factor:{1.,2.,2.5,5.,10.})
        if(factor*magnitude>=peak)return factor*magnitude;
    return 10.*magnitude;
}

void dot(QPainter& draw,const QPointF& point,const QColor& color,qreal radius) {
    draw.setPen(QPen(Qt::white,1.4));
    draw.setBrush(color);
    draw.drawEllipse(point,radius,radius);
    draw.setBrush(Qt::NoBrush);
}
}

FrameTrendView::FrameTrendView(QWidget *parent):QWidget(parent) {
    setObjectName("frameTrends");
    setAccessibleName("逐帧时延与交付完整度");
    setToolTip("帧时延从首个源包发出计至接收端交付。完整度是交付源字节占原帧的比例。横轴按各帧关闭时刻排列。");
    setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);
    setMinimumHeight(178);
    refresh();
}

void FrameTrendView::bind(const Archive& archive) {
    samples=frameMetricSamples(archive);
    cursorNs=0;
    hover=-1;
    runEndNs=samples.isEmpty()?archive.endNs:std::max(archive.endNs,samples.back().timeNs);
    sharedEndNs=0;
    sharedLatency=0;
    double peak=0;
    for(const auto& sample:samples)
        if(sample.latencyMs)peak=std::max(peak,*sample.latencyMs);
    latencyCeiling=peak>0?niceCeiling(peak):100.;
    refresh();
}

void FrameTrendView::seek(qint64 timeNs) {
    if(cursorNs==timeNs)return;
    cursorNs=timeNs;
    refresh();
}

void FrameTrendView::setComparisonScale(qint64 durationNs,double latencyMs) {
    sharedEndNs=durationNs;
    sharedLatency=latencyMs;
    refresh();
}

FrameTrendView::Layout FrameTrendView::chartLayout() const {
    const qreal cardHeight=(height()-82.)/2.;
    const auto plotWidth=std::max(1.,width()-78.);
    if(height()<270) {
        const qreal plotHeight=std::max(10.,(height()-143.)/2.);
        return {{58,48,plotWidth,plotHeight},{58,97+plotHeight,plotWidth,plotHeight}};
    }
    return {{58,65,plotWidth,cardHeight-56},{58,75+cardHeight,plotWidth,cardHeight-56}};
}

qint64 FrameTrendView::timeScale() const {
    return std::max<qint64>(1,sharedEndNs>0?sharedEndNs:runEndNs);
}

qreal FrameTrendView::pixel(qint64 timeNs,const QRectF& plot) const {
    return plot.left()+plot.width()*(double(timeNs)/timeScale());
}

qint64 FrameTrendView::timeAt(qreal x,const QRectF& plot) const {
    return qRound64(timeScale()*std::clamp((x-plot.left())/plot.width(),0.,1.));
}

qsizetype FrameTrendView::nearest(qint64 timeNs) const {
    if(samples.isEmpty())return -1;
    const auto next=std::lower_bound(samples.cbegin(),samples.cend(),timeNs,
        [](const FrameMetricSample& sample,qint64 target){return sample.timeNs<target;});
    const auto index=next-samples.cbegin();
    if(next==samples.cbegin())return 0;
    if(next==samples.cend())return index-1;
    return next->timeNs-timeNs < timeNs-(next-1)->timeNs ? index : index-1;
}

qsizetype FrameTrendView::selected() const {
    if(hover>=0)return hover;
    const auto next=std::upper_bound(samples.cbegin(),samples.cend(),cursorNs,
        [](qint64 target,const FrameMetricSample& sample){return target<sample.timeNs;});
    return next-samples.cbegin()-1;
}

void FrameTrendView::refresh() {
    const auto index=selected();
    QString description=samples.isEmpty()?QString("归档中暂无逐帧数据"):QString("等待第一帧关闭");
    if(index>=0) {
        const auto& sample=samples[index];
        description=QString("源帧 %1，关闭时刻 %2 ms，帧时延 %3，交付完整度 %4")
            .arg(sample.sourceId).arg(sample.timeNs/1.e6,0,'f',1)
            .arg(valueText(sample.latencyMs," ms"),valueText(sample.completenessPct,"%"));
        if(sample.late)description+="，原截止后交付";
    }
    if(accessibleDescription()!=description)setAccessibleDescription(description);
    update();
}

void FrameTrendView::paintEvent(QPaintEvent *) {
    QPainter draw(this);
    draw.setRenderHint(QPainter::Antialiasing);
    if(samples.isEmpty()) {
        draw.setPen(muted);
        draw.drawText(rect(),Qt::AlignCenter,"打开或运行一份归档后查看传输曲线");
        return;
    }
    const auto layout=chartLayout();
    const bool compact=height()<270;
    const auto index=selected();
    const auto* current=index<0?nullptr:&samples[index];
    const qint64 lineTime=hover>=0?current->timeNs:cursorNs;
    const auto endNs=timeScale();
    const int intervals=width()<400?3:5;
    const auto tickNs=qRound64(niceCeiling(endNs/(intervals+.5)));

    draw.setPen(muted);
    const QString context=current
        ? QString("源帧 %1  ·  关闭于 %2 ms").arg(current->sourceId).arg(current->timeNs/1.e6,0,'f',1)
        : QString("等待第一帧关闭");
    draw.drawText(QRectF(12,compact?0:3,width()-24,compact?20:24),Qt::AlignLeft|Qt::AlignVCenter,context);
    if(current && current->late && width()>=310) {
        draw.setPen(amber);
        draw.drawText(QRectF(12,3,width()-24,24),Qt::AlignRight|Qt::AlignVCenter,"原截止后交付");
    }

    using Measure=std::optional<double> FrameMetricSample::*;
    const auto paintPlot=[&](const QRectF& plot,const QString& title,const QString& unit,
                            const QColor& color,double high,Measure measure) {
        const QRectF card(2,plot.top()-(compact?25:35),width()-4,plot.height()+(compact?37:55));
        const auto baseFont=draw.font();
        draw.setPen(Qt::NoPen);
        draw.setBrush(surface);
        draw.drawRoundedRect(card,12,12);
        draw.setBrush(Qt::NoBrush);
        draw.setPen(ink);
        QFont titleFont=baseFont;
        titleFont.setWeight(QFont::DemiBold);
        draw.setFont(titleFont);
        const auto titleY=card.top()+(compact?2:6);
        const auto titleHeight=compact?19:24;
        draw.drawText(QRectF(15,titleY,card.width()-26,titleHeight),Qt::AlignLeft|Qt::AlignVCenter,title);
        draw.setPen(color);
        draw.drawText(QRectF(14,titleY,card.width()-26,titleHeight),Qt::AlignRight|Qt::AlignVCenter,
                      current?valueText(current->*measure,unit):QString("—"));
        draw.setFont(baseFont);

        for(int i=0;i<=2;++i) {
            const double value=high*i/2.;
            const qreal y=plot.bottom()-plot.height()*i/2.;
            draw.setPen(grid);
            draw.drawLine(QPointF(plot.left(),y),QPointF(plot.right(),y));
            draw.setPen(muted);
            draw.drawText(QRectF(6,y-10,45,20),Qt::AlignRight|Qt::AlignVCenter,
                          QString::number(value,'g',5));
        }
        for(qint64 tick=0;tick<=endNs;tick+=tickNs) {
            const qreal x=pixel(tick,plot);
            draw.setPen(grid);
            draw.drawLine(QPointF(x,plot.top()),QPointF(x,plot.bottom()));
        }
        const auto valueY=[&](double value){return plot.bottom()-plot.height()*value/high;};
        draw.save();
        draw.setClipRect(plot.adjusted(-5,-5,5,5));
        if(lineTime>=0 && lineTime<=timeScale()) {
            const auto x=pixel(lineTime,plot);
            draw.setPen(QPen(QColor("#7D8BA2"),1,Qt::DashLine));
            draw.drawLine(QPointF(x,plot.top()),QPointF(x,plot.bottom()));
        }
        QPainterPath path;
        QVector<QPointF> points;
        bool continuous=false;
        for(qsizetype i=0;i<samples.size();++i) {
            const auto& sample=samples[i];
            const auto& value=sample.*measure;
            if(!value) {continuous=false;continue;}
            if(sample.timeNs>timeScale())break;
            const QPointF point(pixel(sample.timeNs,plot),valueY(*value));
            if(continuous)path.lineTo(point);
            else {
                path.moveTo(point);
                if(i+1==samples.size() || !(samples[i+1].*measure) || samples[i+1].timeNs>timeScale())
                    points.append(point);
            }
            if(samples.size()<=55 && (points.isEmpty() || points.back()!=point))points.append(point);
            continuous=true;
        }
        draw.setPen(QPen(color,2.1,Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin));
        draw.drawPath(path);
        for(auto point:points)dot(draw,point,color,2.8);
        if(current && current->timeNs<=timeScale() && current->*measure)
            dot(draw,{pixel(current->timeNs,plot),valueY(*(current->*measure))},current->late?amber:color,5);
        draw.restore();
    };
    paintPlot(layout.latency,"帧时延（ms）"," ms",blue,sharedLatency>0?sharedLatency:latencyCeiling,
              &FrameMetricSample::latencyMs);
    paintPlot(layout.completeness,"交付完整度（%）","%",green,100.,&FrameMetricSample::completenessPct);
    const auto& axis=layout.completeness;
    const bool seconds=endNs>=10'000'000'000LL;
    const double unitNs=seconds?1.e9:1.e6;
    draw.setPen(muted);
    for(qint64 tick=0;tick<=endNs;tick+=tickNs) {
        const qreal x=pixel(tick,axis);
        draw.drawText(QRectF(x-33,axis.bottom()+(compact?13:21),66,17),Qt::AlignCenter,
                      QString::number(tick/unitNs,'g',6));
    }
    draw.drawText(QRectF(axis.left(),axis.bottom()+(compact?29:40),axis.width(),19),Qt::AlignCenter,
                  seconds?"帧关闭时刻（s）":"帧关闭时刻（ms）");
}

void FrameTrendView::mouseMoveEvent(QMouseEvent *event) {
    const auto layout=chartLayout();
    auto active=layout.latency.united(layout.completeness);
    hover=active.contains(event->position())?nearest(timeAt(event->position().x(),layout.latency)):-1;
    setCursor(hover>=0?Qt::CrossCursor:Qt::ArrowCursor);
    refresh();
}

void FrameTrendView::mousePressEvent(QMouseEvent *event) {
    if(event->button()!=Qt::LeftButton)return;
    const auto layout=chartLayout();
    if(layout.latency.united(layout.completeness).contains(event->position()))
        navigate(nearest(timeAt(event->position().x(),layout.latency)));
}

void FrameTrendView::leaveEvent(QEvent *) {
    hover=-1;
    refresh();
}

void FrameTrendView::keyPressEvent(QKeyEvent *event) {
    if(event->key()!=Qt::Key_Left && event->key()!=Qt::Key_Right) {
        QWidget::keyPressEvent(event);
        return;
    }
    hover=-1;
    const auto index=selected();
    navigate(index+(event->key()==Qt::Key_Right?1:-1));
}

void FrameTrendView::navigate(qsizetype index) {
    if(index>=0 && index<samples.size() && onSeek)
        onSeek(samples[index].sourceId,samples[index].timeNs);
}
