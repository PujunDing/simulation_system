package webrtc;

import inet.applications.contract.IApp;
import inet.common.SimpleModule;

simple StereoRtcApp extends SimpleModule like IApp
{
    parameters:
        @class(webrtc::StereoRtcApp);
        bool mediaSender;
        string peer;
        int port = default(9300);
        string plan;
        string outputDir;
        int fragmentBytes;
        string videoCodec;
        int encodedWidth;
        bool gccEnabled = default(false);
        double minimumRate @unit(bps) = default(1Mbps);
        double maximumRate @unit(bps) = default(500Mbps);
        double feedbackInterval @unit(s) = default(50ms);
        double pacingRate @unit(bps);
        double nackGrace @unit(s);
        double nackCheck @unit(s);
        double nackRetry @unit(s);
        int maxNacks;
        double forwardEstimate @unit(s);
        double displayPeriod @unit(s);
        double posePeriod @unit(s);
        double sessionEnd @unit(s);
        double sourceEnd @unit(s);
        int highDscp;
    gates:
        input socketIn;
        output socketOut;
}
