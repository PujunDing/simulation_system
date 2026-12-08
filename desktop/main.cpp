#include "workbench.h"
int main(int argc,char **argv) {
    QApplication app(argc,argv);
    QCommandLineParser args;
    args.setApplicationDescription("沉浸式媒体网络仿真与归档回放");
    args.addHelpOption();
    args.addOptions({{{"r","root"},"Project directory","directory","."},
                     {{"p","python"},"Runner Python interpreter","program","python"},
                     {{"a","archive"},"Open a completed result.json","path"}});
    args.process(app);
    // Let the runner release its native child and finish the cancellation record.
    app.setQuitOnLastWindowClosed(false);
    Workbench window(args.value("root"),args.value("python"));
    QObject::connect(&window,&Workbench::shutdownReady,&app,&QCoreApplication::quit,Qt::QueuedConnection);
    window.show();
    if(args.isSet("archive"))window.openArchive(args.value("archive"));
    return app.exec();
}
