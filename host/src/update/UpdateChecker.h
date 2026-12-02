#pragma once

#include <QObject>
#include <QString>
#include <QStringList>

class QNetworkAccessManager;

namespace windroid {

class UpdateChecker final : public QObject {
    Q_OBJECT

public:
    explicit UpdateChecker(QObject* parent = nullptr);
    ~UpdateChecker() override;

    static QStringList candidateUrls(const QString& source);
    static bool isNewerVersion(const QString& remoteVersion, const QString& currentVersion);

    void checkForUpdates(const QString& source, const QString& currentVersion, bool silent = false);

Q_SIGNALS:
    void updateAvailable(const QString& newVersion, const QString& notes, const QString& downloadUrl);
    void upToDate(const QString& currentVersion, bool silent);
    void checkFailed(const QString& errorMessage, bool silent);

private:
    void fetchNext(QStringList remainingUrls, const QString& originalSource, const QString& currentVersion, bool silent);

    QNetworkAccessManager* network_{};
};

} // namespace windroid
