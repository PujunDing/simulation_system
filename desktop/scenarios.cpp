#include "scenarios.h"
#include "archive.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace {
QString number(double n,int decimals=2) {
    QString s=QString::number(n,'f',decimals);
    if (s.contains('.')) {while(s.endsWith('0'))s.chop(1);if(s.endsWith('.'))s.chop(1);}
    return s;
}
struct Range {
    double lo=std::numeric_limits<double>::infinity(),hi=-std::numeric_limits<double>::infinity();
    void add(double n) {lo=std::min(lo,n);hi=std::max(hi,n);}
    QString display(double scale=1) const {
        if(!std::isfinite(lo))return "—";
        return number(lo*scale)+(lo==hi?"":"–"+number(hi*scale));
    }
};
struct Conditions {QString capacity,rtt,loss,reorder;};
Conditions traceConditions(const QJsonObject& network,const QDir& base,qint64 start,qint64 end) {
    auto damage=network["impairments"].toObject();
    auto lane=network["bottleneck_direction"].toString();
    auto forward=network[lane].toObject();
    double fixedRtt=0;
    for(auto dir:{"uplink","downlink"})for(auto hop:{"ingress","core","egress"})
        fixedRtt+=network[dir].toObject()[hop].toObject()["propagation_ns"].toInteger()/1.e6;
    Conditions c{number(forward["core"].toObject()["capacity_mbps"].toDouble())+" Mbps",
                 number(fixedRtt)+" ms","关闭","关闭"};
    if(damage["mode"]=="none")return c;
    QFile file(base.filePath(damage["trace"].toObject()["path"].toString()));
    if(!file.open(QIODevice::ReadOnly))throw std::runtime_error(("无法读取损伤轨迹  "+file.fileName()).toUtf8().constData());
    auto header=file.readLine().trimmed();
    if(header=="direction,packet_id,action"){
        int count=0;while(!file.atEnd())if(file.readLine().trimmed().endsWith(",drop"))++count;
        c.loss=QString("指定 %1 个包").arg(count);return c;
    }
    if(header!="time_ns,capacity_mbps,forward_base_ns,reverse_base_ns,loss_probability,burst,reorder_probability,reorder_max_ns")
        throw std::runtime_error("无法识别归档的网络损伤轨迹表头");
    Range cap,rtt,loss,reorder,delay;QSet<int> bursts;
    QList<QByteArray> active;
    auto record=[&](const QList<QByteArray>& r) {
        cap.add(r[1].toDouble());rtt.add((r[2].toLongLong()+r[3].toLongLong())/1.e6);
        loss.add(r[4].toDouble());bursts.insert(r[5].toInt());reorder.add(r[6].toDouble());delay.add(r[7].toDouble()/1.e6);
    };
    while(!file.atEnd()){
        auto line=file.readLine().trimmed();if(line.isEmpty())continue;
        auto r=line.split(',');
        if(r.size()!=8)throw std::runtime_error("网络轨迹行字段数错误");
        auto at=r[0].toLongLong();
        if(at>=end)break;
        if(at<=start)active=r;
        else {if(!active.isEmpty()){record(active);active.clear();}record(r);}
    }
    if(!active.isEmpty())record(active);
    c.capacity=cap.display()+" Mbps";c.rtt=rtt.display()+" ms";
    QString model=bursts.size()>1?"IID/GE4":(bursts.contains(1)?"GE4":"IID");
    c.loss=model+" "+loss.display(100)+"%";
    c.reorder=reorder.display(100)+"%（额外延迟上限 "+delay.display()+" ms）";
    return c;
}
}

QList<ScenarioChoice> scenarioChoices(const QString& root,const QString& business) {
    const QDir project(root);
    ScenarioChoice choice;
    // Explicit scenario and archive loading still accept the short validation inputs.
    if(business=="vobree_uplink")
        choice={project.absoluteFilePath("build/longdress-dataset/sequence-300x4/scenario.json"),
                "Longdress · 80 s","完整数据集",true};
    else if(business=="webrtc_stereo_downlink")
        choice={project.absoluteFilePath("build/stereo-long/scenario.json"),"快速转头 · 80 s","实测双目码流"};
    if(QFileInfo(choice.path).isFile())return {choice};
    return {};
}

QJsonObject paperReference(const QString& root,const QJsonObject& net) {
    auto digest=net["impairments"].toObject()["trace"].toObject()["sha256"].toString();
    auto path=root+"/configs/vobree/environments/catalog.json";
    if(digest.isEmpty() || !QFileInfo::exists(path))return {};
    for(auto v:readObject(path)["entries"].toArray()) {
        auto row=v.toObject();if(row["trace_sha256"]==digest)return row;
    }
    return {};
}

QString describeNetwork(const QJsonObject& cfg,const QDir& inputRoot) {
    auto net=cfg["network"].toObject(),window=cfg["window"].toObject();
    auto start=window["start_ns"].toInteger(),end=window["end_ns"].toInteger();
    const auto offset=cfg["path_offset_ms"].toInteger()*1000000LL;
    auto c=traceConditions(net,inputRoot,start+offset,end+offset);
    auto bg=net["background"].toObject();
    QString background=bg["mode"]=="constant"?number(bg["offered_mbps"].toDouble())+" Mbps":(bg["mode"]=="trace"?"释放轨迹":"关闭");
    auto text=QString("窗内正向瓶颈 %1    基础传播 RTT %2    额外背景 %3\n丢包 %4    乱序 %5    观测 [%6, %7) ms    随访 %8 ms")
        .arg(c.capacity,c.rtt,background,c.loss,c.reorder,number(start/1.e6),number(end/1.e6),
            number(window["follow_up_ns"].toInteger()/1.e6));
    if(offset)text+=QString("    轨迹起点 %1 ms").arg(number(offset/1.e6));
    return text;
}

QJsonObject archiveNetworkCondition(const QString& root,const QJsonObject& cfg) {
    const auto net=cfg["network"].toObject();
    const auto paper=paperReference(root,net);
    const auto background=net["background"].toObject();
    QJsonObject condition{{"paper_environment",paper.isEmpty()?QJsonValue(QJsonValue::Null):paper.value("id")},
        {"path_offset_ms",cfg["path_offset_ms"].toInteger()},{"media_direction",net.value("bottleneck_direction")},
        {"background_mode",background.value("mode")}};
    if(background["mode"]=="constant")condition["background_mbps"]=background.value("offered_mbps");
    return condition;
}

QJsonObject withBackground(QJsonObject cfg,double mbps) {
    if(mbps>0){
        auto net=cfg["network"].toObject();
        net["background"]=QJsonObject{{"mode","constant"},{"offered_mbps",mbps},{"packet_bytes",1000}};
        cfg["network"]=net;
        cfg["scenario_id"]=cfg["scenario_id"].toString()+"-bg-"+number(mbps);
    }
    return cfg;
}
