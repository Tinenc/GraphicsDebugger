#pragma once

#include <QByteArray>
#include <QJsonArray>
#include <QJsonObject>
#include <QStringList>

// Local configuration only. Network probes and Agent execution stay in AgentHost.
namespace AIConfiguration
{
constexpr int MaximumOutputTokens = 1000000;

struct Reply
{
  int exitCode = -1;
  QByteArray output;
  QString diagnostic;
};

QJsonArray providerPresets();
bool supportsImageInputOption(const QJsonObject &preset);
bool supportsMaximumOutputTokens(const QJsonObject &preset, const QString &baseUrl);
bool handles(const QStringList &arguments);
Reply execute(const QStringList &arguments, const QByteArray &input);
}
