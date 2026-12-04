// These checks are evaluated by the C++ compiler. Implementations belong to adapters.
#include <sim/contracts.hpp>

#include <type_traits>

static_assert(std::is_abstract_v<sim::IVoBreeSender>);
static_assert(std::is_abstract_v<sim::IWebRtcSender>);
static_assert(std::is_abstract_v<sim::ICoreClassifier>);
static_assert(std::is_abstract_v<sim::IMediaSource>);
static_assert(std::is_abstract_v<sim::ICodecTiming>);
static_assert(std::is_abstract_v<sim::IReceiver>);
static_assert(std::is_abstract_v<sim::IEventSink>);
static_assert(std::is_abstract_v<sim::IReplayReader>);
static_assert(std::is_abstract_v<sim::IReplayStore>);
static_assert(std::is_abstract_v<sim::IRunController>);

static_assert(!std::is_convertible_v<sim::SimTime, sim::SimDuration>);
static_assert(!std::is_convertible_v<sim::ByteCount, sim::SimTime>);
