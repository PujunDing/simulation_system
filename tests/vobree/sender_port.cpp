#include "CloudSender.h"
#include <cassert>
#include <sstream>
#include <type_traits>

static_assert(std::is_base_of_v<sim::IVoBreeSender,vo::CloudSender>);
static_assert(!std::is_abstract_v<vo::CloudSender>);

int main(int argc, char** argv) {
    assert(argc==2);
    std::ostringstream journal;
    vo::CloudSender model(load_fec_policy(argv[1]), {{{0,0,0,0,0,1,1}}}, journal, 1,.25,34,400);
    sim::IVoBreeSender& port=model;
    sim::PointCloudFrame frame{{{88},{0}},{{0},{0},{180000000}},sim::CloudGranularity::FecGroup,
                               {{{7},{4800},4,.5}}};
    auto release=port.release(frame);
    assert(std::get<sim::SenderStep>(release).wake_at->ns==0);
    assert(std::holds_alternative<sim::PortError>(port.release(frame)));
    auto first=std::get<sim::SenderStep>(port.on_timer({0})).ready.at(0);
    assert(std::get<sim::CloudFragment>(first.fragment).kind==sim::CloudPacketKind::FrameDescription);
    assert(first.requested_dscp==34);
    sim::CloudFeedback report{{100},{100},{},sim::CloudRateReport{1,200,.04,.12}};
    assert(std::holds_alternative<sim::PortError>(port.on_feedback({99},report)));
    assert(model.appliedReport()==0 && model.ceilingMbps()==400.);
    port.on_feedback({101},report);
    assert(model.appliedReport()==1 && model.ceilingMbps()==200.);
    report.aggregate=sim::CloudRateReport{2,100,.03,.1};
    port.on_feedback({375000100},report);
    assert(model.appliedReport()==1 && model.ceilingMbps()==200.);
    report.aggregate.reset();
    assert(std::holds_alternative<sim::PortError>(port.on_feedback({200},report)));
}
