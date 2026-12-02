#include "UpdateChecker.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QUrl>
#include <QVersionNumber>

namespace windroid {

namespace {
QString normalizeVersionString(const QString& raw) {
    QString v = raw.trimmed();
    if (v.startsWith(QLatin1Char('v'), Qt::CaseInsensitive)) {
        v = v.mid(1);
    }
    const int plusIdx = v.indexOf(QLatin1Char('+'));
    if (plusIdx >= 0) v = v.left(plusIdx);
    const int dashIdx = v.indexOf(QLatin1Char('-'));
    if (dashIdx >= 0) v = v.left(dashIdx);
    return v;
}

QString extractGitHubSlug(const QString& source) {
    const QString trimmed = source.trimmed();
    static const QRegularExpression fullUrlRe(QStringLiteral(R"(^https?://github\.com/([A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+?)(?:\.git)?/?$)"));
    const auto fullMatch = fullUrlRe.match(trimmed);
    if (fullMatch.hasMatch()) return fullMatch.captured(1);

    static const QRegularExpression slugRe(QStringLiteral(R"(^([A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+)$)"));
    const auto slugMatch = slugRe.match(trimmed);
    if (slugMatch.hasMatch()) return slugMatch.captured(1);

    return {};
}
} // namespace

UpdateChecker::UpdateChecker(QObject* parent)
    : QObject(parent), network_(new QNetworkAccessManager(this)) {}

UpdateChecker::~UpdateChecker() = default;

QStringList UpdateChecker::candidateUrls(const QString& source) {
    const QString trimmed = source.trimmed();
    if (trimmed.isEmpty()) return {};

    const QString slug = extractGitHubSlug(trimmed);
    if (!slug.isEmpty()) {
        return {
            QStringLiteral("https://raw.githubusercontent.com/%1/main/version.json").arg(slug),
            QStringLiteral("https://raw.githubusercontent.com/%1/master/version.json").arg(slug),
            QStringLiteral("https://api.github.com/repos/%1/releases/latest").arg(slug),
        };
    }
    return {trimmed};
}

bool UpdateChecker::isNewerVersion(const QString& remoteVersion, const QString& currentVersion) {
    const auto remote = QVersionNumber::fromString(normalizeVersionString(remoteVersion));
    const auto current = QVersionNumber::fromString(normalizeVersionString(currentVersion));
    if (remote.isNull() || current.isNull()) return false;
    return QVersionNumber::compare(remote, current) > 0;
}

void UpdateChecker::checkForUpdates(const QString& source, const QString& currentVersion, bool silent) {
    const QStringList urls = candidateUrls(source);
    if (urls.isEmpty()) {
        Q_EMIT checkFailed(QStringLiteral("No update repository or manifest URL configured."), silent);
        return;
    }
    fetchNext(urls, source.trimmed(), currentVersion, silent);
}

void UpdateChecker::fetchNext(
    QStringList remainingUrls,
    const QString& originalSource,
    const QString& currentVersion,
    bool silent
) {
    if (remainingUrls.isEmpty()) {
        Q_EMIT checkFailed(QStringLiteral("Could not fetch update manifest from %1").arg(originalSource), silent);
        return;
    }

    const QString url = remainingUrls.takeFirst();
    QNetworkRequest req{QUrl(url)};
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    req.setRawHeader("User-Agent", "WinDroidRemote-Host");
    req.setRawHeader("Accept", "application/json");
    req.setTransferTimeout(8000);

    QNetworkReply* reply = network_->get(req);
    connect(reply, &QNetworkReply::finished, this, [this, reply, remainingUrls, originalSource, currentVersion, silent]() {
        reply->deleteLater();
        if (reply->error() != QNetworkReply::NoError) {
            if (!remainingUrls.isEmpty()) {
                fetchNext(remainingUrls, originalSource, currentVersion, silent);
            } else {
                Q_EMIT checkFailed(reply->errorString(), silent);
            }
            return;
        }

        const QByteArray payload = reply->readAll();
        QJsonParseError parseError{};
        const QJsonDocument doc = QJsonDocument::fromJson(payload, &parseError);
        if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
            if (!remainingUrls.isEmpty()) {
                fetchNext(remainingUrls, originalSource, currentVersion, silent);
            } else {
                Q_EMIT checkFailed(QStringLiteral("Invalid update manifest JSON."), silent);
            }
            return;
        }

        const QJsonObject obj = doc.object();
        QString remoteVersion = obj.value(QStringLiteral("version")).toString().trimmed();
        QString notes = obj.value(QStringLiteral("notes")).toString().trimmed();
        QString downloadUrl = obj.value(QStringLiteral("windows_url")).toString().trimmed();

        if (remoteVersion.isEmpty() && obj.contains(QStringLiteral("tag_name"))) {
            remoteVersion = obj.value(QStringLiteral("tag_name")).toString().trimmed();
            notes = obj.value(QStringLiteral("body")).toString().trimmed();
            const QJsonArray assets = obj.value(QStringLiteral("assets")).toArray();
            for (const auto& item : assets) {
                const QJsonObject asset = item.toObject();
                const QString name = asset.value(QStringLiteral("name")).toString();
                if (name.endsWith(QStringLiteral(".exe"), Qt::CaseInsensitive)) {
                    downloadUrl = asset.value(QStringLiteral("browser_download_url")).toString();
                    break;
                }
            }
            if (downloadUrl.isEmpty()) {
                downloadUrl = obj.value(QStringLiteral("html_url")).toString().trimmed();
            }
        }

        if (downloadUrl.isEmpty()) {
            downloadUrl = obj.value(QStringLiteral("repo_url")).toString().trimmed();
        }
        if (downloadUrl.isEmpty()) {
            const QString slug = extractGitHubSlug(originalSource);
            if (!slug.isEmpty()) {
                downloadUrl = QStringLiteral("https://github.com/%1/releases/latest").arg(slug);
            } else {
                downloadUrl = originalSource;
            }
        }

        if (remoteVersion.isEmpty()) {
            if (!remainingUrls.isEmpty()) {
                fetchNext(remainingUrls, originalSource, currentVersion, silent);
            } else {
                Q_EMIT checkFailed(QStringLiteral("Update manifest does not contain a version field."), silent);
            }
            return;
        }

        if (isNewerVersion(remoteVersion, currentVersion)) {
            Q_EMIT updateAvailable(normalizeVersionString(remoteVersion), notes, downloadUrl);
        } else {
            Q_EMIT upToDate(currentVersion, silent);
        }
    });
}

} // namespace windroid
