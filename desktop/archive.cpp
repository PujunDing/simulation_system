#include "archive.h"
#include <stdexcept>

static void fail(const QString& message) { throw std::runtime_error(message.toUtf8().constData()); }

static QByteArray readFile(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) fail(path + "  " + file.errorString());
    return file.readAll();
}
static QJsonObject parse(const QByteArray& data, const QString& origin) {
    QJsonParseError error;
    auto doc = QJsonDocument::fromJson(data,&error);
    if (error.error != QJsonParseError::NoError || !doc.isObject()) fail(origin + "  JSON 格式错误");
    return doc.object();
}
QJsonObject readObject(const QString& path) { return parse(readFile(path),path); }
static QString checkedPath(const QDir& dir, const QJsonObject& ref) {
    QString name = ref["path"].toString();
    QFileInfo path(dir.filePath(name));
    QString canonical = path.canonicalFilePath();
    if (name.isEmpty() || QDir::isAbsolutePath(name) || canonical.isEmpty() ||
        !canonical.startsWith(QFileInfo(dir.absolutePath()).canonicalFilePath()+"/",Qt::CaseInsensitive))
        fail("归档引用越界或文件不存在  "+name);
    return canonical;
}
static QString checked(const QDir& dir, const QJsonObject& ref) {
    const auto canonical=checkedPath(dir,ref);
    QFile file(canonical);
    if (!file.open(QIODevice::ReadOnly)) fail(canonical);
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (!hash.addData(&file) || hash.result().toHex() != ref["sha256"].toString().toLatin1())
        fail("归档文件 SHA-256 不符  "+ref["path"].toString());
    return canonical;
}
template<class Consumer> static void readRows(const QString& name,Consumer consume) {
    QFile file(name);
    if (!file.open(QIODevice::ReadOnly)) fail(name);
    int line = 0;
    while (!file.atEnd()) {
        auto data = file.readLine().trimmed();
        if (!data.isEmpty()) consume(parse(data,name+"  行 "+QString::number(++line)));
    }
}
void Archive::loadPointPreview(const QString& path) {
    const auto preview=readObject(path);
    QHash<qint64,QJsonArray> canonical;
    QHash<qint64,QJsonObject> canonicalRefs;
    static const QRegularExpression digest("^[0-9a-f]{64}$");
    pointDir=QFileInfo(path).absoluteDir();
    for(const auto& entry:preview["frames"].toArray()) {
        const auto frame=entry.toObject();
        const auto source=frame["source_frame_id"].toInteger(-1);
        if(source<0 || canonical.contains(source) || canonicalRefs.contains(source))
            fail("点云预览的素材帧编号无效");
        if(frame.contains("points_ref")) {
            const auto ref=frame["points_ref"].toObject();
            const auto name=ref["path"].toString();
            if(frame.contains("points") || !name.startsWith("point-previews/") || QDir::cleanPath(name)!=name ||
               name.contains('\\') || name.contains(':') || !digest.match(ref["sha256"].toString()).hasMatch())
                fail("点云预览分片引用无效");
            canonicalRefs.insert(source,ref);
        } else {
            if(!frame["points"].isArray())fail("点云预览的采样数据无效");
            canonical.insert(source,frame["points"].toArray());
        }
    }
    if(!preview.contains("aliases")) {
        points=std::move(canonical);
        pointRefs=std::move(canonicalRefs);
        return;
    }
    const auto aliases=preview["aliases"];
    if(!aliases.isArray())fail("点云预览的共享帧映射格式错误");
    const auto rows=aliases.toArray();
    for(const auto& entry:rows) {
        const auto pair=entry.toArray();
        if(pair.size()!=2)fail("点云预览的共享帧映射格式错误");
        const auto source=pair[0].toInteger(-1);
        const auto origin=pair[1].toInteger(-1);
        if(source<0 || points.contains(source) || pointRefs.contains(source))
            fail("点云预览的共享帧映射无效");
        if(canonical.contains(origin))points.insert(source,canonical.value(origin));
        else if(canonicalRefs.contains(origin))pointRefs.insert(source,canonicalRefs.value(origin));
        else fail("点云预览的共享帧映射无效");
    }
}
QJsonArray Archive::previewPoints(qint64 source) const {
    const auto ref=pointRefs.constFind(source);
    if(ref==pointRefs.cend())return points.value(source);
    const auto hash=(*ref)["sha256"].toString();
    const auto key=(*ref)["path"].toString()+'\n'+hash;
    for(const auto& entry:pointCache)if(entry.first==key)return entry.second;

    QJsonArray samples;
    try {
        const auto path=checkedPath(pointDir,*ref);
        const auto bytes=readFile(path);
        if(QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex()!=hash.toLatin1())
            fail("点云预览分片 SHA-256 不符  "+path);
        const auto doc=QJsonDocument::fromJson(bytes);
        if(!doc.isArray())fail("点云预览分片 JSON 格式错误  "+path);
        samples=doc.array();
    } catch(const std::runtime_error& e) {
        qWarning().noquote()<<QString::fromUtf8(e.what());
    }
    constexpr qsizetype cachedFrames=4;
    if(pointCache.size()==cachedFrames)pointCache.removeFirst();
    pointCache.append({key,samples});
    return samples;
}
Archive Archive::load(const QString& name) {
    Archive a;
    auto index = readObject(name);
    if (index["status"] != "completed") fail("运行尚无完成结果  "+index["failure_reason"].toString());
    auto files = index["artifacts"].toObject();
    QDir dir(QFileInfo(name).absolutePath());
    auto artifact = [&](const QString& key){return checked(dir,files[key].toObject());};
    a.id=index["run_id"].toString(); a.directory=dir.absolutePath();
    a.business=index["business"].toString();
    a.comparison=index["comparison"].toString();
    a.summary=readObject(artifact("summary"));
    auto snapshot=artifact("scenario_snapshot");
    a.scenario=readObject(snapshot);
    a.launchScenario=files.contains("worker_scenario") ? artifact("worker_scenario") : snapshot;
    auto win=a.scenario["window"].toObject();
    a.endNs=win["end_ns"].toInteger()+win["follow_up_ns"].toInteger();
    a.loadMediaAssets(dir,files);
    readRows(artifact("queue_stats"),[&](auto o){a.queues.append(o);});
    readRows(artifact("frames"),[&](auto o){a.frames.append(o);});
    QSet<qint64> closed;
    QHash<qint64,qint64> sourceByTx;
    for(const auto& f:a.frames) {
        const auto tx=f["tx_frame_id"].toInteger();
        sourceByTx.insert(tx,f["source_frame_id"].toInteger());
        const auto detail=f["arrivals"].toObject();
        if(!detail.isEmpty())
            a.arrivals.insert(tx,{detail["first_ns"].toInteger(-1),detail["before_close_ns"].toInteger(-1),
                                  detail["last_ns"].toInteger(-1),detail["after_close_count"].toInteger()});
    }
    readRows(artifact("events"),[&](auto o){
        auto kind=o["event_type"].toString();
        auto d=o["details"].toObject();
        auto tx=o["tx_frame_id"].toInteger(-1);
        if (kind=="frame_closed") closed.insert(tx);
        if (a.cloud() && kind=="packet_received" && o["direction"]=="uplink") {
            const QString role=d["role"].toString();
            if(role=="source" || role=="metadata" || role=="repair" || role=="retransmission") {
                if(!sourceByTx.contains(tx) || sourceByTx[tx]!=o["source_frame_id"].toInteger(-1))
                    fail("接收分组与归档源帧关联不一致");
                const auto t=o["sim_time_ns"].toInteger();
                if(t<=a.endNs) a.arrivals[tx].receive(t,closed.contains(tx));
            }
        }
        if (kind=="display_slot") {
            a.marks.append({o["sim_time_ns"].toInteger(),d["outcome"].toString()});
            a.events.append({o["sim_time_ns"].toInteger(),d["displayed_tx_frame_id"].toInteger(-1),
                d["displayed_source_frame_id"].toInteger(-1),-1,d["outcome"].toString()});
        } else if (a.cloud() && (kind=="unit_recovered" || kind=="frame_closed" || kind=="frame_delivered" || kind=="frame_generated")) {
            if(kind=="frame_delivered")a.marks.append({o["sim_time_ns"].toInteger(),d["mode"].toString()});
            a.events.append({o["sim_time_ns"].toInteger(),o["tx_frame_id"].toInteger(),
                o["source_frame_id"].toInteger(),d["unit_id"].toInteger(-1),kind});
        }
    });
    if(files.contains("wait_trace")) {
        QFile trace(artifact("wait_trace"));
        if(!trace.open(QIODevice::ReadOnly))fail(trace.fileName());
        const auto headers=trace.readLine().trimmed().split(',');
        auto field=[&](QByteArray name){auto n=headers.indexOf(name);if(n<0)fail("接收器等待日志缺列 "+name);return n;};
        const auto tx=field("tx_frame_id"),src=field("source_frame_id"),event=field("event"),decision=field("decision"),
              history=field("history_frames"),checks=field("checks"),extensions=field("extensions"),
              extraUnits=field("extra_units"),extraBytes=field("extra_source_bytes"),soft=field("soft_deadline_ns"),
              instant=field("time_ns"),groups=field("recovered_units"),bytes=field("recovered_source_bytes");
        while(!trace.atEnd()) {
            const auto line=trace.readLine().trimmed();if(line.isEmpty())continue;
            auto cells=line.split(',');
            if(cells.size()!=headers.size())fail("接收器等待日志列数不符");
            auto number=[&](qsizetype i){
                bool ok=false;auto value=cells[i].toLongLong(&ok);if(!ok)fail("等待日志含无效数值");return value;
            };
            auto id=number(tx);
            if(!sourceByTx.contains(id) || sourceByTx[id]!=number(src))fail("等待日志源帧关联不一致");
            auto& w=a.waitChecks[id];
            if(cells[event]=="first_arrival") {
                w.startMode=QString::fromUtf8(cells[decision]);w.history=number(history);w.softDeadline=number(soft);
            } else if(cells[event]=="soft_check") {
                const auto action=cells[decision]=="extend"?QString("续等"):QString("停止");
                w.decisions.append(QString("%1 ms · %2 · 当前恢复 %3 组 / %4 B")
                    .arg(number(instant)/1.e6,0,'f',3).arg(action).arg(number(groups)).arg(QLocale().toString(number(bytes))));
            } else if(cells[event]=="close") {
                w.checks=number(checks);w.extensions=number(extensions);
                w.extraUnits=number(extraUnits);w.extraBytes=number(extraBytes);
                if(headers.contains("receiver_deadline_ns")) {
                    w.mode=QString::fromUtf8(cells.value(field("wait_mode")));
                    w.receiverDeadline=number(field("receiver_deadline_ns"));
                    w.originalUnits=number(field("recovered_by_original_deadline_units"));
                    w.originalBytes=number(field("recovered_by_original_deadline_bytes"));
                }
            }
        }
    }
    if (files.contains("network_activity")) {
        try {
            a.networkActivity.read(artifact("network_activity"), a.id, a.endNs, false);
        } catch (const std::exception&) {
            a.networkActivity = {};
        }
    }
    if (files.contains("network_queue") && a.endNs>0) {
        QFile trace(artifact("network_queue"));
        if (!trace.open(QIODevice::ReadOnly)) fail(trace.fileName());
        auto header=trace.readLine().trimmed().split(',');
        int traffic=header.indexOf("traffic"),stamp=header.indexOf("time_ns"),action=header.indexOf("event");
        if (std::min({traffic,stamp,action})<0) fail("无法解析瓶颈队列表头");
        while (!trace.atEnd()) {
            auto r=trace.readLine().split(',');
            if(r.value(traffic)=="background" && r.value(action)=="enqueue")
                a.backgroundBins.insert(std::clamp<int>(512.*r.value(stamp).toLongLong()/a.endNs,0,511));
        }
    }
    if (!files.contains("network_queue") && a.endNs > 0) {
        for (const auto& window : a.networkActivity.windows())
            if (window.background)
                a.backgroundBins.insert(std::clamp<int>(512. * window.startNs / a.endNs, 0, 511));
    }
    return a;
}
QJsonObject Archive::loadMediaAssets(const QDir& dir, const QJsonObject& refs) {
    const auto artifact = [&](const QString& key){return checked(dir,refs[key].toObject());};
    auto media=readObject(artifact("media_manifest"));
    asset=media["asset_id"].toString();
    codec=media["codec"].toString();
    width=media["encoded_width_px"].toInteger();
    height=media["encoded_height_px"].toInteger();
    if(cloud()) {
        for (const auto& entry:media["frames"].toArray()) {
            const auto frame=entry.toObject();
            sourceGroupCounts.insert(frame["source_frame_id"].toInteger(),frame["units"].toArray().size());
        }
    }
    if(refs.contains("preview_points"))loadPointPreview(artifact("preview_points"));
    if(refs.contains("stereo_preview"))loadStereoPreview(artifact("stereo_preview"));
    return media;
}
void Archive::loadStereoPreview(const QString& path) {
    auto index=readObject(path);
    const bool decoded=index["provenance"]=="decoded_stereo_video";
    if (cloud() || index["asset_id"]!=asset || (!decoded && index["provenance"]!="illustrative_stereo_render"))
        fail("双目素材与当前轨迹的 asset_id 或来源标记不符");
    QHash<qint64,QPair<QString,QString>> images;
    QDir dir(QFileInfo(path).absolutePath());
    for (const auto& entry:index["frames"].toArray()) {
        auto o=entry.toObject(); auto source=o["source_frame_id"].toInteger(-1);
        if (source<0 || images.contains(source)) fail("双目素材帧号缺失或重复");
        images.insert(source,{checked(dir,o["left"].toObject()),checked(dir,o["right"].toObject())});
    }
    eyes=std::move(images);
    eyeSource=decoded?"实测码流解码预览 · 按接收端显示时刻回放":"同一场景双相机示范素材 · 交付轨迹回放";
}
DisplayState Archive::at(qint64 t) const {
    DisplayState state;
    if (!cloud()) {
        // Recorded display slots determine both eyes, including the initial wait and held image.
        auto it=std::upper_bound(events.begin(),events.end(),t,[](qint64 n,const Event& e){return n<e.t;});
        if (it != events.begin()) { --it; state={it->tx,it->source,it->kind,{}}; }
        else state.outcome="initial_wait";
        return state;
    }
    // Show the last receiver decision. Before the first decision, inspect the first generated AU.
    for (const auto& e:events) {
        if (e.t>t) break;
        if ((state.tx<0 && e.kind=="frame_generated") || e.kind=="frame_closed" || e.kind=="frame_delivered") {
            state.tx=e.tx; state.source=e.source; state.outcome=e.kind;
        }
    }
    for (const auto& e:events) {
        if (e.t>t) break;
        if (e.tx==state.tx && e.kind=="unit_recovered") state.units.insert(e.unit);
    }
    // When the receiver closes, the archived handoff (including an empty handoff) owns the mask.
    for (const auto& f:frames) {
        if(f["tx_frame_id"].toInteger()!=state.tx || f["frame_closed_ns"].toInteger()>t)continue;
        auto delivery=f["delivered_ns"];
        if(delivery.isDouble() && delivery.toInteger()>t)break;
        state.units.clear();
        if(delivery.isDouble())
            for(const auto& id:f["unit_ids"].toArray())state.units.insert(id.toInteger());
        break;
    }
    return state;
}
