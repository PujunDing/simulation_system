import inet.applications.contract.IApp;
import inet.common.SimpleModule;

simple VoBreeApp extends SimpleModule like IApp
{
    parameters:
        @class(vo::VoBreeApp);
        bool isSender = default(false);
        int mediaSeed = default(62101);
        int highDscp = default(34);
        double scoreFloor = default(0.25);
        double openingCeiling = default(400);
        bool rebaseDelayFloor = default(false);
        bool corroborateDrain = default(false);
        string waitMode = default("adaptive");
        double waitCostPerMs = default(0.001);
        int receiveGraceNs = default(0);
        int minCollectionNs = default(0);
        int endNs;
    gates:
        input socketIn;
        output socketOut;
}
