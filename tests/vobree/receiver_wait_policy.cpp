#include "../../models/apps/vobree/Receiver.h"
#include <iostream>

int main() {
    int failed=0;
    const auto expect=[&](bool condition,const char* caseName){
        if(!condition){std::cerr<<caseName<<'\n';++failed;}
    };
    const std::vector<vo::Unit> units{{1,9600,8,.8},{2,2400,2,.4}};

    vo::RxFrame receiving;
    receiving.initialize(units,80.);
    receiving.arrive(0,0,40.);
    expect(vo::extendLowCompleteness(receiving,45.),"Recent symbols need no frame description to justify another check");
    expect(!vo::extendLowCompleteness(receiving,55.),"An idle incomplete frame must close");
    expect(!vo::extendLowCompleteness(receiving,80.),"The original hard deadline is final");
    expect(!vo::extendLowCompleteness(receiving,39.),"Future arrivals may not justify waiting");
    receiving.arrive(0,0,54.);
    expect(!vo::extendLowCompleteness(receiving,55.),"Duplicate symbols do not count as progress");

    vo::RxFrame sufficient;
    sufficient.initialize(units,80.);
    sufficient.arrive(-1,0,35.);
    for(int i=0;i<8;++i)sufficient.arrive(0,i,36.+i);
    expect(!vo::extendLowCompleteness(sufficient,45.),"Exactly 80% recovery needs no additional grace");

    vo::RxFrame lateMetadata;
    lateMetadata.initialize(units,80.);
    lateMetadata.arrive(1,1,4.);
    lateMetadata.arrive(1,2,5.);
    lateMetadata.arrive(-1,0,40.);
    expect(vo::extendLowCompleteness(lateMetadata,41.),"FEC completion can be imminent when the description arrives");
    expect(!vo::extendLowCompleteness(lateMetadata,42.),"A completed group must not prolong an idle frame");

    vo::DeadlineProbe controller;
    expect(controller.firstCheck(0.,20.,150.)==120., "First frame checks at the 120 ms startup budget");
    expect(controller.firstCheck(67.,93.,217.)==193., "An observed 6 ms delay shifts the next frame check");
    expect(controller.firstCheck(134.,255.,284.)==264., "Arrival correction is bounded to 10 ms");
    expect(controller.firstCheck(200.,348.,350.)==348., "The first check cannot precede the first arrival");
    expect(controller.firstCheck(300.,420.,425.)==425., "A check cannot pass the frame's hard deadline");

    vo::RxFrame probeFrame;
    probeFrame.initialize(units,150.);
    probeFrame.arrive(-1,0,25.);
    for(int i=0;i<7;++i)probeFrame.arrive(0,i,105.+i);
    probeFrame.arrive(0,7,119.);
    expect(controller.check(probeFrame,120.,false)==vo::ProbeTrigger::progress,
           "Low completeness and distinct recent symbols justify a wait");
    probeFrame.arrive(0,7,135.);
    expect(controller.check(probeFrame,136.,false)==vo::ProbeTrigger::explore,
           "A stalled low frame may try one check even after a duplicate");
    expect(controller.check(probeFrame,141.,false)==vo::ProbeTrigger::stalled,
           "A blind trial is not extended again without evidence");
    expect(controller.check(probeFrame,141.,true)==vo::ProbeTrigger::history,
           "Projected gains can support a low-completeness frame during the cooldown");
    expect(controller.check(probeFrame,150.,true)==vo::ProbeTrigger::deadline,
           "Probe evidence cannot override the hard deadline");

    controller.closed(true,5.,0,12000,.001);
    expect(controller.budgetMs()==120., "A probe with no actual gain cannot enlarge the budget");
    controller.closed(true,5.,2400,12000,.001);
    expect(controller.budgetMs()==125., "Productive late recovery adds 5 ms to subsequent budgets");
    controller.closed(false,0.,0,12000,.001);
    for(int i=0;i<3;++i)controller.closed(true,0.,0,12000,.001);
    expect(controller.budgetMs()==125., "Missing frames do not count toward stable observed frames");
    controller.closed(true,0.,0,12000,.001);
    expect(controller.budgetMs()==120., "Four quiet observations retain 75 percent of the excess budget");
    expect(controller.check(probeFrame,141.,false)==vo::ProbeTrigger::stalled,
           "Blind probes respect the inter-frame cooldown");
    controller.closed(true,0.,0,12000,.001);
    expect(controller.check(probeFrame,141.,false)==vo::ProbeTrigger::explore,
           "After cooldown low frames can test for newly recoverable bytes again");
    for(int i=0;i<12;++i)controller.closed(true,5.,2400,12000,.001);
    expect(controller.budgetMs()==145., "Repeated useful extensions keep a 5 ms reserve under 150 ms");
    for(int i=0;i<100;++i)controller.closed(true,5.,1,12000,.001);
    expect(controller.budgetMs()==105., "Recovery below the cost threshold permits bounded decay");

    vo::RxFrame aboveTarget;
    aboveTarget.initialize({{1,9500,1,.8},{2,500,1,.4}},150.);
    aboveTarget.arrive(-1,0,25.);
    aboveTarget.arrive(0,0,119.);
    expect(controller.check(aboveTarget,120.,true)==vo::ProbeTrigger::sufficient,
           "Once the target is met, a partial frame can close immediately at its check");

    return failed?1:0;
}
