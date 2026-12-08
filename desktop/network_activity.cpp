#include "network_activity.h"
#include <algorithm>
#include <stdexcept>

namespace {
constexpr qint64 maxWindowNs = 100'000'000;
constexpr qint64 maxLineBytes = 4096;

[[noreturn]] void invalid() {
    throw std::runtime_error("Invalid network activity journal");
}

std::array<HopActivity, 3> parseHops(const QJsonValue& value) {
    const auto hops = value.toArray();
    if (hops.size() != 3) invalid();
    std::array<HopActivity, 3> result;
    for (int i = 0; i < 3; ++i) {
        const auto fields = hops.at(i).toArray();
        if (fields.size() != 5) invalid();
        for (const auto& field : fields)
            if (field.toInteger(-1) < 0) invalid();
        result[i] = {fields[0].toInteger(), fields[1].toInteger(), fields[2].toInteger(),
                     fields[3].toInteger(), fields[4].toInteger()};
    }
    return result;
}
}

bool NetworkActivity::read(const QString& filename, const QString& runId, qint64 endNs, bool live) {
    QFile file(filename);
    if (!file.open(QIODevice::ReadOnly)) {
        if (live && !offset && !file.exists()) return false;
        invalid();
    }
    if (offset > file.size() || !file.seek(offset)) invalid();
    const auto before = offset;
    // Bound live work even after the user returns to a busy or minimized window.
    for (int i = 0; !file.atEnd() && (!live || i < 256); ++i) {
        const auto line = file.readLine(maxLineBytes + 1);
        if (!line.endsWith('\n')) {
            if (live && line.size() < maxLineBytes) break;
            invalid();
        }
        const auto row = QJsonDocument::fromJson(line).object();
        const auto start = row["start_ns"].toInteger(-1);
        const auto end = row["end_ns"].toInteger(-1);
        const auto expected = data.isEmpty() ? 0 : data.back().endNs;
        if (row["version"].toInteger(-1) != 1 || row["run_id"].toString() != runId ||
            start != expected || end <= start || end > endNs || end - start > maxWindowNs ||
            !row["background"].isBool())
            invalid();
        data.append({start, end, parseHops(row["uplink"]), parseHops(row["downlink"]),
                     row["background"].toBool()});
        offset = file.pos();
    }
    if (!live && (data.isEmpty() || data.back().endNs != endNs)) invalid();
    return before != offset;
}

const ActivityWindow *NetworkActivity::at(qint64 cursorNs) const {
    const auto next = std::upper_bound(data.cbegin(), data.cend(), cursorNs,
        [](qint64 time, const ActivityWindow& window) { return time < window.endNs; });
    return next == data.cbegin() ? nullptr : &*(next - 1);
}
