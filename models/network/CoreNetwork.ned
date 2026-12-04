import inet.networklayer.configurator.ipv4.Ipv4NetworkConfigurator;
import inet.node.inet.Router;
import inet.node.inet.StandardHost;
import inet.queueing.queue.PacketQueue;

simple CoreQueue extends PacketQueue
{
    parameters:
        @class(CoreQueue);
        string direction;
        string policy = default("A");
        int highDscp = default(34);
        bool clearDscp = default(false);
        int highWeight = default(3);
        int ordinaryWeight = default(1);
        int bufferBytes @unit(B) = default(32768B);
}

simple CoreTrace
{
    parameters:
        @class(CoreTrace);
}

channel TracedLink extends ned.DatarateChannel
{
    @class(TracedLink);
    string direction = default("");
    string impairmentFile = default("");
}

network CoreNetwork
{
    parameters:
        int pathSeed = default(0);
        string pathForwardDirection = default("uplink");
        double pathOffset @unit(s) = default(0s);
        double upIngressRate @unit(bps) = default(100Mbps);
        double upIngressDelay @unit(s) = default(2ms);
        double downEgressRate @unit(bps) = default(100Mbps);
        double downEgressDelay @unit(s) = default(2ms);
        double upCoreRate @unit(bps) = default(10Mbps);
        double upCoreDelay @unit(s) = default(6ms);
        double downCoreRate @unit(bps) = default(10Mbps);
        double downCoreDelay @unit(s) = default(6ms);
        double upEgressRate @unit(bps) = default(100Mbps);
        double upEgressDelay @unit(s) = default(2ms);
        double downIngressRate @unit(bps) = default(100Mbps);
        double downIngressDelay @unit(s) = default(2ms);
        string impairmentFile = default("");
    submodules:
        configurator: Ipv4NetworkConfigurator;
        trace: CoreTrace;
        sender: StandardHost { gates: pppg[1]; }
        r1: Router { gates: pppg[3]; }
        r2: Router { gates: pppg[3]; }
        receiver: StandardHost { gates: pppg[1]; }
        bgLeft: StandardHost { gates: pppg[1]; }
        bgRight: StandardHost { gates: pppg[1]; }
    connections:
        sender.pppg$o[0] --> TracedLink { datarate=parent.upIngressRate; delay=parent.upIngressDelay; } --> r1.pppg$i[0];
        r1.pppg$o[0] --> TracedLink { datarate=parent.downEgressRate; delay=parent.downEgressDelay; } --> sender.pppg$i[0];
        r1.pppg$o[1] --> TracedLink { datarate=parent.upCoreRate; delay=parent.upCoreDelay; direction="uplink"; impairmentFile=parent.impairmentFile; } --> r2.pppg$i[0];
        r2.pppg$o[0] --> TracedLink { datarate=parent.downCoreRate; delay=parent.downCoreDelay; direction="downlink"; impairmentFile=parent.impairmentFile; } --> r1.pppg$i[1];
        r2.pppg$o[1] --> TracedLink { datarate=parent.upEgressRate; delay=parent.upEgressDelay; } --> receiver.pppg$i[0];
        receiver.pppg$o[0] --> TracedLink { datarate=parent.downIngressRate; delay=parent.downIngressDelay; } --> r2.pppg$i[1];
        bgLeft.pppg$o[0] --> TracedLink { datarate=parent.upIngressRate; delay=parent.upIngressDelay; } --> r1.pppg$i[2];
        r1.pppg$o[2] --> TracedLink { datarate=parent.downEgressRate; delay=parent.downEgressDelay; } --> bgLeft.pppg$i[0];
        r2.pppg$o[2] --> TracedLink { datarate=parent.upEgressRate; delay=parent.upEgressDelay; } --> bgRight.pppg$i[0];
        bgRight.pppg$o[0] --> TracedLink { datarate=parent.downIngressRate; delay=parent.downIngressDelay; } --> r2.pppg$i[2];
}
