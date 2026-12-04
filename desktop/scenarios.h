#pragma once
#include <QtCore>

struct ScenarioChoice {
    QString path, label, group;
    bool paper=false, preferred=false;
};
QList<ScenarioChoice> scenarioChoices(const QString& root,const QString& business);
QJsonObject paperReference(const QString& root,const QJsonObject& network);
// Reconstruct the network context of a legacy archive from the link/trace in its verified snapshot.
QJsonObject archiveNetworkCondition(const QString& root,const QJsonObject& scenario);
QString describeNetwork(const QJsonObject& scenario,const QDir& inputRoot);
QJsonObject withBackground(QJsonObject scenario,double mbps);
