#include "Receiver.h"
#include <cassert>
int main() {
    vo::RxFrame f;
    f.initialize({{81,2200,2,.8},{99,1900,2,.05}},12.);
    f.arrive(0,0,1.);
    f.arrive(0,0,2.);
    f.arrive(0,2,3.); // distinct repair attains rank, but no frame description yet
    f.arrive(1,1,4.);
    assert(f.observed(5.)[2]==0.);
    f.arrive(-1,0,6.);
    assert(f.groups[0].ready(f.meta)==8.);
    assert(f.observed(7.)[2]==0.);
    assert(f.observed(8.)[2]==2200./4100.);
    f.arrive(1,1,9.);
    f.arrive(1,2,13.); // after the common hard deadline
    assert(f.observed(20.)[2]==2200./4100.);
    assert(!f.groups[0].systematic(f.meta));
    assert(f.innovativeTimes.size()==3);
    vo::RxFrame empty;
    empty.initialize(f.units,10.);
    assert(empty.observed(10.)[2]==0.);
    // 1.5% of source bytes became usable in the last 15 ms. With the same
    // arrival tape, the cheaper waiting cost accepts the resulting benefit.
    vo::RxFrame partial;
    partial.initialize({{1,15,1,1.},{2,985,1,1.}},100.);
    partial.arrive(-1,0,0.);
    partial.arrive(0,0,19.);
    assert(vo::assessWait(partial,{}, {},20.,.0005).extend);
    assert(!vo::assessWait(partial,{}, {},20.,.002).extend);
}
