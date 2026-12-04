#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace fec_fit {
inline constexpr std::array<double,6> losses{.015,.025,.035,.05,.075,.12};
inline constexpr std::array<double,6> repeats{.03,.12,.30,.50,.70,.90};
inline constexpr std::array<double,6> loads{.55,.70,.85,1.,1.15,1.35};
inline int nearest(const std::array<double,6>& centers,double x) {
    int selected=0;
    for(int j=1;j<6;++j)
        if(std::abs(x-centers[j])<std::abs(x-centers[selected])) selected=j;
    return selected;
}
inline int key(int a,int b,int c,int ratio) {return (((a*6+b)*6+c)*7+ratio/5);}
}

struct FecPrediction {double mean=-1,p10=-1;};
struct FecPolicy {
    std::array<FecPrediction,6*6*6*7> table{};
    int fallback=-1;
};
struct FecDecision {
    int ratio_pct=0;
    double pred_mean=0,pred_p10=0;
};
inline FecPolicy load_fec_policy(const std::filesystem::path& file) {
    std::ifstream in(file); std::string line;
    if(!in || !std::getline(in,line)) throw std::runtime_error("FEC lookup file unavailable");
    FecPolicy model;
    int rows=0;
    while(std::getline(in,line)){
        if(line.empty()) continue;
        std::replace(line.begin(),line.end(),',',' ');
        std::istringstream fields(line);
        int a,b,c,r,fb; double mu,q;
        if(!(fields>>a>>b>>c>>r>>mu>>q>>fb) || a<0||a>=6||b<0||b>=6||c<0||c>=6||
           r<0||r>30||r%5||fb<0||fb>30||fb%5||!(mu>=0&&mu<=100&&q>=0&&q<=100))
            throw std::runtime_error("Invalid FEC lookup cell");
        auto& cell=model.table[fec_fit::key(a,b,c,r)];
        if(cell.mean>=0 || (model.fallback>=0 && model.fallback!=fb)) throw std::runtime_error("Inconsistent FEC lookup");
        cell={mu,q};model.fallback=fb;++rows;
    }
    if(rows!=static_cast<int>(model.table.size())) throw std::runtime_error("Incomplete FEC lookup");
    return model;
}
inline FecDecision decide_fec(int K,long long base_wire_bytes,double gcc_mbps,double prior_fps,
                               double loss,double consecutive,double report_age_ms,const FecPolicy& model){
    if(model.fallback<0||K<=0||base_wire_bytes<=0||gcc_mbps<=0||prior_fps<=0)
        throw std::runtime_error("Invalid FEC budget inputs");
    bool stale=!std::isfinite(loss)||!std::isfinite(consecutive)||report_age_ms>375.;
    int a=fec_fit::nearest(fec_fit::losses,stale?.03:loss);
    int b=fec_fit::nearest(fec_fit::repeats,stale?.03:consecutive);
    double src_load=8.*base_wire_bytes*prior_fps/(.8e6*gcc_mbps);
    int c=fec_fit::nearest(fec_fit::loads,src_load);
    // Physical upper bound on available service from generation to sender expiry.
    // No queue state is assumed here; the downstream pacer still enforces actual admission.
    double wire_limit=gcc_mbps*1.e6*.112/8.;
    double best=1.e9;
    FecDecision result{};
    for(int r=0;r<=30;r+=5){
        long long repairs=static_cast<long long>(K)*r/100;
        if(r>0 && base_wire_bytes+1248LL*repairs>wire_limit) break;
        const auto& y=model.table[fec_fit::key(a,b,c,r)];
        if(stale){
            if(r<=model.fallback) result={r,y.mean,y.p10};
            continue;
        }
        const double deficit=std::max({0.,94.-y.mean,90.-y.p10});
        if(deficit<best){result={r,y.mean,y.p10};best=deficit;}
    }
    return result;
}
