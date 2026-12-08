"""Distinguish a sustained propagation shift from an increasing queue in the native observer."""
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))
from models.network.run import CLANG, environment


def test_stable_delay_floor_rebases_without_ignoring_queue_growth():
    source = """
#include "models/apps/vobree/Observer.h"
#include <cassert>

void observe(vo::Observer& observer, double now, double minimum, double mean, double trend) {
    observer.transitCount = 100;
    observer.transitMin = minimum;
    observer.transitSum = mean * observer.transitCount;
    observer.trend = trend;
    observer.rate = observer.target;
    observer.guardTarget(now);
    observer.lastUpdate = now;
}

int main() {
    vo::Observer legacy, revised, congested, slowlyGrowing;
    revised.rebaseDelayFloor = true;
    congested.rebaseDelayFloor = true;
    slowlyGrowing.rebaseDelayFloor = true;
    for (auto* observer : {&legacy, &revised, &congested, &slowlyGrowing}) {
        observer->target = 250;
        observer->loss = .03;
        observe(*observer, 100, 10, 11, 0);
    }
    for (int i=2; i<=14; ++i) {
        observe(legacy, i*100, 25, 27, 0);
        observe(revised, i*100, 25, 27, 0);
        observe(congested, i*100, 25, 38, .7);
    }
    assert(legacy.drain && legacy.target < 150);
    assert(!revised.drain && revised.target > 200);
    assert(congested.drain && congested.target < 150);

    for (int i = 2; i <= 11; ++i) {
        const double minimum = 25. + 3. * (i - 2);
        observe(slowlyGrowing, i * 100, minimum, minimum + 1., .15);
    }
    assert(slowlyGrowing.drain && slowlyGrowing.delayFloorRebases == 0);

    vo::Observer gated;
    gated.rebaseDelayFloor = true;
    gated.corroborateDrain = true;
    gated.target = 250;
    gated.loss = .03;
    observe(gated, 100, 10, 11, 0);
    observe(gated, 200, 25, 26, 0);
    observe(gated, 300, 25, 26, 0);
    const double firstCut = gated.target;
    assert(gated.drain && firstCut < 250);
    observe(gated, 400, 26, 27, 0);
    assert(gated.target == firstCut);
    observe(gated, 500, 27, 38, .7);
    assert(gated.drain && gated.target < firstCut);
}
"""
    build = ROOT / "build"
    build.mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="delay-guard-", dir=build) as folder:
        test = Path(folder)/"delay_guard.cpp"
        test.write_text(source, encoding="ascii")
        binary = test.with_suffix(".exe")
        env = dict(environment(), TEMP=folder, TMP=folder)
        subprocess.run([CLANG/"clang++.exe", "-std=c++17", "-I"+str(ROOT), test, "-o", binary],
                       check=True, cwd=folder, env=env)
        subprocess.run([binary], check=True, cwd=folder, env=env)
