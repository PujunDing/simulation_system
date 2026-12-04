import inet.applications.udpapp.UdpBasicApp;

simple BackgroundTraceApp extends UdpBasicApp
{
    parameters:
        @class(BackgroundTraceApp);
        string traceFile;
        messageLength = 1B;
        sendInterval = 1s;
}
