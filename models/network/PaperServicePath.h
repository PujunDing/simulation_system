#pragma once
#include <omnetpp.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <istream>
#include <sstream>
#include <vector>

// Section 4.3 joint_fifo service_path.csv, impairment.csv and packet_reorder.csv,
// normalized into one 50 ms table. The draw salts and GE transitions match vo_measured.cpp.
class PaperServicePath {
    struct Slot {
        double rate; // bits per second
        int64_t forwardNs, reverseNs;
        double loss;
        bool burst;
        double reorder;
        int64_t maxSkewNs;
    };
    std::vector<Slot> slots;
    static constexpr int64_t widthNs = 50'000'000;
    bool inBurst = false, bad = false;
    uint64_t ordinal = 0, seed = 0;
    omnetpp::simtime_t lastReverseArrival = 0;
    static double mix(uint64_t z) {
        z = (z^(z>>30))*UINT64_C(0xbf58476d1ce4e5b9);
        z = (z^(z>>27))*UINT64_C(0x94d049bb133111eb);
        return double((z^(z>>31))>>11)*0x1.0p-53;
    }
    double uniform(uint64_t salt) const {
        return mix(seed+UINT64_C(0x9e3779b97f4a7c15)*(ordinal+salt));
    }
    double reorderUniform(uint64_t salt) const {
        return mix((seed^salt)+UINT64_C(0x9e3779b97f4a7c15)*ordinal);
    }
    size_t index(omnetpp::simtime_t t) const {
        return std::min(slots.size()-1,size_t(t.inUnit(omnetpp::SIMTIME_NS)/widthNs));
    }
  public:
    static constexpr const char *header = "time_ns,capacity_mbps,forward_base_ns,reverse_base_ns,loss_probability,burst,reorder_probability,reorder_max_ns";
    void load(std::istream& input, uint64_t networkSeed) {
        seed = networkSeed;
        std::string line;
        while (std::getline(input,line)) {
            std::replace(line.begin(),line.end(),',',' ');
            std::istringstream row(line);
            Slot s{}; int64_t time; int ge;
            if (!(row>>time>>s.rate>>s.forwardNs>>s.reverseNs>>s.loss>>ge>>s.reorder>>s.maxSkewNs) ||
                time!=int64_t(slots.size())*widthNs || !std::isfinite(s.rate) || s.rate<=0 ||
                s.forwardNs<0 || s.reverseNs<0 || !(s.loss>=0 && s.loss<1) ||
                (ge!=0 && ge!=1) || !(s.reorder>=0 && s.reorder<=1) || s.maxSkewNs<0)
                throw omnetpp::cRuntimeError("Invalid archived path slot: %s",line.c_str());
            s.burst=bool(ge);
            s.rate*=1e6;
            slots.push_back(s);
        }
        if (slots.empty()) throw omnetpp::cRuntimeError("Empty archived path");
    }
    bool active() const { return !slots.empty(); }
    // Effective service rate integrates residual frame bits across any crossed slot.
    // The native datarate channel remains responsible for the full busy interval.
    double frameRate(omnetpp::simtime_t start, int64_t bits) const {
        size_t i=index(start);
        const double initial=slots[i].rate;
        if (i+1==slots.size()) return initial;
        double remaining=bits;
        omnetpp::simtime_t cursor=start;
        while (i+1<slots.size()) {
            auto boundary=omnetpp::SimTime(int64_t(i+1)*widthNs,omnetpp::SIMTIME_NS);
            double available=(boundary-cursor).dbl()*slots[i].rate;
            if (remaining<=available) break;
            remaining-=available;
            cursor=boundary;
            ++i;
        }
        if (cursor==start) return initial;
        return bits/((cursor-start).dbl()+remaining/slots[i].rate);
    }
    struct Transit { omnetpp::simtime_t lag; bool lost; bool delayed; };
    Transit forward(omnetpp::simtime_t lastBit) {
        const Slot& s=slots[index(lastBit)];
        ++ordinal;
        bool lost;
        if (s.burst) {
            if (!inBurst) bad=uniform(5104018)<s.loss;
            inBurst=true;
            lost=bad;
            const double draw=uniform(5104017);
            bad=bad ? draw>=.25 : draw<s.loss*.25/(1.-s.loss);
        } else {
            inBurst=false;
            lost=uniform(1100301)<s.loss;
        }
        bool delayed=!lost && lastBit<omnetpp::SimTime(150) &&
            reorderUniform(UINT64_C(0x62cfe742ad93741b))<s.reorder;
        double ns=s.forwardNs;
        if (delayed) ns+=s.maxSkewNs*reorderUniform(UINT64_C(0xbafa951c36e54109));
        return {omnetpp::SimTime(ns*1e-9),lost,delayed};
    }
    omnetpp::simtime_t reverse(omnetpp::simtime_t start,omnetpp::simtime_t lastBit) {
        auto lag=omnetpp::SimTime(slots[index(start)].reverseNs,omnetpp::SIMTIME_NS);
        lastReverseArrival=std::max(lastBit+lag,lastReverseArrival+omnetpp::SimTime(1,omnetpp::SIMTIME_NS));
        return lastReverseArrival-lastBit;
    }
};
