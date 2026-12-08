#pragma once
// Online form of receiver.py and joint_clock.py. All times below are receiver-clock milliseconds.
#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>
#include <limits>
#include <map>
#include <set>
#include <vector>

namespace vo {
constexpr double never = std::numeric_limits<double>::infinity();
constexpr double fecServiceMs = 2.;
struct Unit {
    int id, bytes, k;
    double score;
    std::array<int,7> quotas{};
};
struct RxGroup {
    std::set<int> symbols;
    int sources = 0;
    double nearAt = never, rankAt = never, sourceAt = never;
    void receive(const Unit& u, int symbol, double t, std::vector<double>& source,
                 std::vector<double>& innovative) {
        if (!symbols.insert(symbol).second) return;
        const int n = static_cast<int>(symbols.size());
        if (symbol < u.k) {
            source.push_back(t);
            if (++sources == u.k) sourceAt=t;
        }
        if (n <= u.k) innovative.push_back(t);
        if (n == u.k) rankAt=t;
        if (n == std::max(1,u.k-2)) nearAt=t;
    }
    double ready(double meta) const {
        return std::min(std::max(sourceAt,meta),std::max(rankAt,meta)+fecServiceMs);
    }
    bool systematic(double meta) const {return std::max(sourceAt,meta)<=ready(meta);}
};

using Features=std::array<double,5>;
struct RxFrame {
    struct Recovery { int index; bool systematic; };
    std::vector<Unit> units;
    std::vector<RxGroup> groups;
    std::vector<double> sourceTimes, innovativeTimes;
    double first=never, meta=never, hard=0, firstLoss=NAN;
    int bytes=0, k=0;
    void initialize(const std::vector<Unit>& input, double hardTime) {
        units=input; groups.resize(units.size()); hard=hardTime;
        for (auto& u:units) {bytes+=u.bytes; k+=u.k;}
    }
    void arrive(int group,int symbol,double t) {
        if (t>hard) return;
        first=std::min(first,t);
        if (group<0) meta=std::min(meta,t);
        else groups.at(group).receive(units.at(group),symbol,t,sourceTimes,innovativeTimes);
    }
    Features observed(double t) const {
        if (meta>t) return {};
        int recovered=0, near=0;
        for (size_t i=0;i<units.size();++i) {
            if(groups[i].ready(meta)<=t) recovered+=units[i].bytes;
            if(std::max(groups[i].nearAt,meta)<=t) near+=units[i].bytes;
        }
        const auto count=[](const auto& times,double at){return std::upper_bound(times.begin(),times.end(),at)-times.begin();};
        return {1.,double(count(sourceTimes,t))/k,double(recovered)/bytes,
                double(count(innovativeTimes,t)-count(innovativeTimes,t-15.))/k,double(near-recovered)/bytes};
    }
    double checkpoint() const {
        std::vector<std::pair<double,int>> ready;
        int total=0;
        for(size_t i=0;i<units.size();++i) {
            const double at=groups[i].ready(meta);
            if(at<=hard){ready.emplace_back(at,units[i].bytes);total+=units[i].bytes;}
        }
        std::sort(ready.begin(),ready.end());
        int sum=0;
        for(auto [t,m]:ready){sum+=m;if(sum>=.8*total)return t-first;}
        return hard-first;
    }
};
inline double lossDistance(double a,double b) {
    return std::isfinite(a)&&std::isfinite(b)?std::pow((a-b)/.03,2):0.;
}
inline double softAge(const RxFrame& f,const std::vector<RxFrame*>& history) {
    const double window=f.hard-f.first;
    if(history.size()<6)return std::min(150.,window);
    std::vector<std::pair<double,double>> v;
    double total=0;
    for(auto* h:history){const double w=1./(1.+lossDistance(h->firstLoss,f.firstLoss));v.emplace_back(h->checkpoint(),w);total+=w;}
    std::stable_sort(v.begin(),v.end(),[](auto a,auto b){return a.first<b.first;});
    double acc=0,prevP=0,prevT=v.front().first,age=v.back().first;
    for(auto [t,w]:v){
        const double p=(acc+.5*w)/total;
        if(p>=.60){age=prevT+(t-prevT)*(.6-prevP)/(p-prevP);break;}
        prevP=p;prevT=t;acc+=w;
    }
    return std::min(window,std::max(5.,5.*std::ceil(age/5.)));
}
inline double lossAt(const std::map<double,double>& reports,double t) {
    auto it=reports.upper_bound(t);
    return it==reports.begin()?NAN:std::prev(it)->second;
}
struct WaitDecision {
    bool extend = false;
    int historyHorizons = 0, fallbackHorizons = 0;
};
// One extra soft-check step when recovery is incomplete and the receiver has
// evidence of progress. now and hard use the receiver's millisecond clock.
inline bool extendLowCompleteness(const RxFrame& f,double now,double target=.8) {
    if(now>=f.hard || f.bytes<=0)return false;
    if(f.observed(now)[2]>=target)return false;
    // Symbols may arrive before the frame description. Keep their evidence
    // available even when the frame has not yet exposed any recoverable bytes.
    const auto firstFuture=std::upper_bound(f.innovativeTimes.begin(),f.innovativeTimes.end(),now);
    if(firstFuture!=f.innovativeTimes.begin() && *std::prev(firstFuture)>now-15.)return true;
    const double next=std::min(f.hard,now+5.);
    return std::any_of(f.groups.begin(),f.groups.end(),[&](const auto& group){
        const double ready=group.ready(f.meta);
        return ready>now && ready<=next;
    });
}
enum class ProbeTrigger { sufficient, progress, history, explore, stalled, deadline };

// One receiver owns this controller for the lifetime of the session. Release,
// first arrival, checks and the hard deadline use the shared simulation clock.
class DeadlineProbe {
public:
    static constexpr double stepMs = 5.;

    double firstCheck(double release, double first, double hard) {
        const double arrivalAge = std::max(0., first-release);
        if(!std::isfinite(referenceArrivalMs))referenceArrivalMs=arrivalAge;
        const double correction = std::clamp(arrivalAge-referenceArrivalMs, -10., 10.);
        referenceArrivalMs += (arrivalAge-referenceArrivalMs)/8.;
        const double check = release+std::max(100., budget+correction);
        return std::min(hard, std::max(first, check));
    }

    ProbeTrigger check(const RxFrame& frame, double now, bool estimatedGain) {
        constexpr double target = .95;
        if(now>=frame.hard)return ProbeTrigger::deadline;
        if(frame.observed(now)[2]>=target)return ProbeTrigger::sufficient;
        if(extendLowCompleteness(frame,now,target))return ProbeTrigger::progress;
        if(estimatedGain)return ProbeTrigger::history;
        if(cooldown>0)return ProbeTrigger::stalled;
        cooldown=8;
        return ProbeTrigger::explore;
    }

    // Count only bytes actually recovered during the extra wait. A cost of
    // 0.001 per ms requires 0.5% of a source frame for a 5 ms trial.
    void closed(bool hadInput, double extraMs, int bytesGained, int sourceBytes, double cost) {
        if(cooldown>0)--cooldown;
        if(!hadInput)return;
        if(extraMs>0. && bytesGained>sourceBytes*cost*extraMs){
            budget=std::min(145., budget+stepMs);
            quietFrames=0;
        }else if(++quietFrames==4){
            const double remaining=.75*(budget-minimumBudget);
            budget=minimumBudget+(remaining<.25 ? 0. : remaining);
            quietFrames=0;
        }
    }

    double budgetMs() const {return budget;}

private:
    static constexpr double minimumBudget = 105.;
    double budget = 120.;
    double referenceArrivalMs = never;
    int cooldown = 0;
    int quietFrames = 0;
};

inline WaitDecision assessWait(const RxFrame& f,const std::vector<RxFrame*>& history,
                               const std::map<double,double>& reports,double now,double costPerMs = .001) {
    WaitDecision decision;
    const double age=now-f.first;
    const auto x=f.observed(now);
    const std::array<double,5> scale{1.,.2,.2,.08,.15};
    const double currentLoss=lossAt(reports,now);
    for(double horizon:{5.,10.,20.,30.}){
        const double h=std::min(horizon,f.hard-now);
        if(h<=0)break;
        const double gridEnd=5.*std::ceil((h-1e-10)/5.);
        std::vector<std::pair<double,double>> matches;
        for(auto it=history.rbegin();it!=history.rend();++it){
            auto& prior=**it;
            const double t=prior.first+age;
            if(t+gridEnd>prior.hard+1e-9)continue;
            auto ref=prior.observed(t);
            double dist=lossDistance(lossAt(reports,t),currentLoss);
            for(size_t j=0;j<x.size();++j)dist+=std::pow((ref[j]-x[j])/scale[j],2);
            matches.emplace_back(dist,prior.observed(t+gridEnd)[2]-ref[2]);
        }
        double expected;
        if(matches.size()>=6){
            ++decision.historyHorizons;
            std::stable_sort(matches.begin(),matches.end(),[](auto a,auto b){return a.first<b.first;});
            double sum=0,w=0;
            for(size_t j=0;j<std::min<size_t>(10,matches.size());++j){
                const double weight=1./(1.+matches[j].first);sum+=weight*matches[j].second;w+=weight;
            }
            expected=sum/w*h/gridEnd;
        }else{
            ++decision.fallbackHorizons;
            expected=(x[2]-f.observed(std::max(f.first,now-15.))[2]+std::min(x[3],x[4]))*h/15.;
        }
        if(std::min(expected,1.-x[2])>costPerMs*h){decision.extend=true;break;}
        if(h>=f.hard-now)break;
    }
    return decision;
}
}
