#pragma once
// Port of the aggregate receiver estimator in the calibrated vo_measured.cpp.
#include <algorithm>
#include <limits>
#include <cmath>
#include <deque>
#include <unordered_set>
namespace vo {
struct Observer {
    int high=0,finalized=0,missing=0,expected=0;
    int previous_missing_trials=0, consecutive_missing=0;
    bool previous_missing=false;
    double repeat_loss=.03;
    std::unordered_set<int> seen;
    long long bytes=0; double trend=0,rate=0,loss=0,target=230,gFirst=-1,gLastSend=0,gLastRecv=0,prevSend=0,prevRecv=0;
    int groupCount=0; double lastUpdate=0;
    // Delay offset cancels against a recent receiver-observed minimum.
    double transitMin=std::numeric_limits<double>::infinity(), transitSum=0.;
    int transitCount=0, highReports=0, lowReports=0;
    std::deque<std::pair<double,double>> intervalMinima;
    bool drain=false;
    bool rebaseDelayFloor=false;
    bool corroborateDrain=false;
    int delayFloorRebases=0;
    std::deque<double> candidateFloors;

    // Remember the last observed service level during congestion; both the estimate
    // and upward probing are based exclusively on already-received media reports.
    bool drainedBefore=false, previousDrain=false;
    double kneeRate=0.;
    int clearReports=0;

    void updateRecovery(double now, double queued) {
        if(drain) {
            if(!previousDrain && rate>0.) kneeRate=rate;
            drainedBefore=true;
        }
        previousDrain=drain;
        clearReports=(!drain && queued<12. && trend<.20) ? clearReports+1 : 0;
        if(!drainedBefore || clearReports<2 || rate<=0. || kneeRate<=0. || loss>=.10) return;
        const double validated=.95*kneeRate;
        const double headroomEvidence=1.03*kneeRate;
        const bool belowKnownRate=target<validated;
        const bool improvedDelivery=rate>headroomEvidence && rate>=.85*target;
        if(belowKnownRate || improvedDelivery) {
            const double gain=std::exp(std::log(1.05)*(now-lastUpdate)/100.);
            const double ceiling=improvedDelivery ? 1.18*rate : validated;
            target=std::min(485.,std::max(target,std::min(target*gain,ceiling)));
        }
    }

    void guardTarget(double now) {
        if(transitCount==0){candidateFloors.clear();return;}
        while(!intervalMinima.empty() && now-intervalMinima.front().first>30000.)
            intervalMinima.pop_front();
        intervalMinima.emplace_back(now,transitMin);
        double baseline=transitMin;
        for(const auto& item:intervalMinima) baseline=std::min(baseline,item.second);
        const double meanTransit=transitSum/transitCount;
        const double localSpread=meanTransit-transitMin;
        double queued=meanTransit-baseline;
        const bool alreadyDraining=drain;
        highReports=queued>=12. ? highReports+1 : 0;
        lowReports=queued<=6. ? lowReports+1 : 0;
        if(highReports>=2) drain=true;
        if(lowReports>=2) drain=false;
        // An old minimum can belong to a faster propagation state. During a
        // drain, wait for multiple low-loss reports with little local spread and
        // a flat delay trend before dropping that stale reference.
        if(rebaseDelayFloor && drain && transitMin-baseline>=10. && localSpread<=4. &&
                std::abs(trend)<=.20 && loss<.10) {
            candidateFloors.push_back(transitMin);
            if(candidateFloors.size()>4)candidateFloors.pop_front();
            const auto bounds=std::minmax_element(candidateFloors.begin(),candidateFloors.end());
            // An entire stable window is required. Small pairwise changes can
            // accumulate over several reports when a real queue is growing.
            if(candidateFloors.size()==4 && *bounds.second-*bounds.first<=4.) {
                intervalMinima.clear();
                intervalMinima.emplace_back(now,transitMin);
                queued=localSpread;
                drain=false;
                highReports=lowReports=0;
                candidateFloors.clear();
                ++delayFloorRebases;
            }
        }else candidateFloors.clear();
        const bool freshCongestion=queued>=12. &&
            (trend>.50 || (trend>.20 && localSpread>=6.) || (trend>.08 && loss>=.10));
        if(drain && rate>0. && (!corroborateDrain || !alreadyDraining || freshCongestion))
            target=std::max(50.,std::min(target,.94*rate));
        updateRecovery(now,queued);
        transitMin=std::numeric_limits<double>::infinity(); transitSum=0.; transitCount=0;
    }

    void arrive(double at, double sent, int seq, int ipBytes) {
        const double transit = at-sent;
        transitMin = std::min(transitMin,transit);
        transitSum += transit; ++transitCount;
        bytes+=ipBytes; high=std::max(high,seq);
        if(seq>finalized)seen.insert(seq);
        // Receiver-only holdback in sequence space avoids flagging modest reordering as permanent loss.
        while(finalized+512<high){
            ++finalized; ++expected;
            const bool gap=!seen.erase(finalized);
            missing+=gap;
            if(previous_missing){++previous_missing_trials;consecutive_missing+=gap;}
            previous_missing=gap;
        }
        if(gFirst<0){gFirst=gLastSend=sent;gLastRecv=at;return;}
        if(sent<gFirst)return;
        if(sent-gFirst<5){gLastSend=std::max(gLastSend,sent);gLastRecv=at;return;}
        if(groupCount>0){
            double difference=(gLastRecv-prevRecv)-(gLastSend-prevSend);
            trend=.90*trend+.10*std::clamp(difference,-12.,12.);
        }
        ++groupCount;prevSend=gLastSend;prevRecv=gLastRecv;gFirst=gLastSend=sent;gLastRecv=at;
    }
    void report(double now) {
        const double elapsed=now-lastUpdate;
        const double sample=bytes*.008/elapsed;
        rate=rate?(.70*rate+.30*sample):sample;
        if(expected)loss=.72*loss+.28*double(missing)/expected;
        if(previous_missing_trials)repeat_loss=.72*repeat_loss+.28*double(consecutive_missing)/previous_missing_trials;
        previous_missing_trials=consecutive_missing=0;
        double factor=std::exp(.12*elapsed/1000);
        if(bytes==0) target=std::max(50.,target*.92);
        else if(trend>.50 && rate>0) target=std::max(50.,std::min(target*.94,1.01*rate));
        else if(loss>.12 && trend>.08)target=std::max(50.,target*.93);
        else if(trend<.20)target=std::min({485.,std::max(target,rate*1.24+12),target*factor});
        guardTarget(now);
        lastUpdate=now;bytes=0;expected=missing=0;
    }
};

}
