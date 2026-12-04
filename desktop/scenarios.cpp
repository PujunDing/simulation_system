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
    QList<ScenarioChoice> result;
    QSet<QString> listed;
    const QDir environments(root+"/configs/vobree/environments");
    const auto catalogPath=environments.filePath("catalog.json");
    if(business=="vobree_uplink" && QFileInfo::exists(catalogPath)) {
        auto catalog=readObject(catalogPath);
        for(auto v:catalog["entries"].toArray()){
            auto e=v.toObject();
            QString path=QFileInfo(environments.filePath(e["scenario"].toString())).absoluteFilePath();
            if(!QFileInfo::exists(path))continue;
            listed.insert(path);
            // All eight paper scenarios share this source. The network is chosen separately.
            if(e["id"]==catalog["default"])
                result.append({path,"Longdress · 4 帧","论文参考工况",true,true});
        }
        const auto longReplay=QDir(root).filePath("build/long-vobree/scenario-mid280.json");
        if(QFileInfo::exists(longReplay))
            result.append({longReplay,"Longdress · 长时回放","论文参考工况",true,false});
    }
    QDirIterator it(root+"/configs",{"*.json"},QDir::Files,QDirIterator::Subdirectories);
    while(it.hasNext()){
        QString path=QFileInfo(it.next()).absoluteFilePath();QString name=QFileInfo(path).fileName();
        if(listed.contains(path) || (!name.contains("scenario") && !name.contains("competition")))continue;
        auto cfg=readObject(path);
        if(cfg["business"]!=business || !cfg.contains("network"))continue;
        auto net=cfg["network"].toObject();auto bg=net["background"].toObject();
        bool stress=bg["mode"]!="none";QString label=cfg["scenario_id"].toString();
        bool continuous=QFileInfo(path).dir().dirName()=="continuous" && label=="vobree-mid280-continuous-wait";
        if (continuous) {
            auto mediaPath=QDir(root).filePath(cfg["media_manifest"].toObject()["path"].toString());
            if(!QFileInfo::exists(mediaPath))continue;
            auto n=readObject(mediaPath)["frames"].toArray().size();
            result.append({path,QString("连续帧 · 自适应等待（mid280，%1 帧）").arg(n),"论文参考工况",true,false});
            continue;
        }
        const bool sunflower=name=="scenario-measured-h264.json" || name=="scenario-measured-h265.json";
        const bool headMotion=name=="scenario-head-motion-h264.json" || name=="scenario-head-motion-h265.json";
        if(sunflower || headMotion){
            const bool avc=name.endsWith("-h264.json");
            const QString title=sunflower?"Big Buck Bunny":"快速转头";
            result.append({path,title+" · "+(avc?"H.264":"H.265"),"实测双目码流",false,sunflower && avc});
            continue;
        }
        if(name=="scenario-gcc.json")label="GCC / NACK 示例";
        else if(business=="webrtc_stereo_downlink" && name=="scenario.json")label="H.264 · 及时重传";
        else if(name=="scenario-late.json")label="H.265 · 迟到重传";
        else if(name.contains("competition"))label="共享瓶颈 · "+label;
        // A default alias of a published paper scenario should appear only once in the menu.
        if(business=="vobree_uplink" && name=="scenario.json" && !stress && !listed.isEmpty())continue;
        result.append({path,label,stress?"额外背景竞争压力测试":"协议验证",false,false});
    }
    std::stable_sort(result.begin(),result.end(),[](const auto& a,const auto& b){
        if(a.paper!=b.paper)return a.paper;
        if(a.preferred!=b.preferred)return a.preferred;
        if((a.group=="实测双目码流")!=(b.group=="实测双目码流"))return a.group=="实测双目码流";
        if(a.paper && b.paper)return false;
        return a.label<b.label;
    });
    return result;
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
