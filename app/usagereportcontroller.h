/***************************************************************************
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 2 of the License, or     *
 *   (at your option) any later version.                                   *
 *                                                                         *
 ***************************************************************************/

#ifndef USAGEREPORTCONTROLLER_H
#define USAGEREPORTCONTROLLER_H

#include <QObject>
#include <QElapsedTimer>
#include <QJsonObject>
#include <QPointer>
#include <QTimer>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>

class AppSettings;
class LocalProjectsManager;
class MerginApi;
class QQmlEngine;
class QJSEngine;

class UsageReportController : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON

  public:
    explicit UsageReportController( AppSettings *appSettings,
                                    LocalProjectsManager *localProjectsManager,
                                    MerginApi *merginApi,
                                    QObject *parent = nullptr );
    ~UsageReportController() override;

    /**
     * Returns the instance created in main() as the QML singleton, it is not owned by the QML engine.
     * The instance has to exist before QML accesses it.
     */
    static UsageReportController *create( QQmlEngine *qmlEngine, QJSEngine *jsEngine );

  public slots:
    void trackFeature( const QString &key );
    void incrementCounter( const QString &key, int amount = 1 );

    //! Tracks external GNSS usage, does nothing for the internal provider
    void trackExternalProvider( const QString &providerId, const QString &providerType, const QString &providerName );

    void startProjectLoadTimer();
    void finishProjectLoadTimer();

    // Temporary: bypass interval check for testing
    void forceSubmitSnapshot();

    void startPingTimer();
    void startSnapshotTimer();

  signals:
    //! Emitted after a snapshot was submitted and the sent data was reset
    void snapshotSubmitted();

  private slots:
    void onInternetConnectionChecked( bool isOnline );
    void onWorkspaceServiceDetailsFinished();
    void onUsageReportSent( bool success );

  private:
    void setData( const QString &key, const QVariant &value );
    void trySubmitSnapshot();
    void submitSnapshot( bool force ); // Temporary: remove force param when removing forceSubmitSnapshot

    /**
     * Returns the snapshot body to send, creates the telemetry id if it does not exist yet.
     * \a sentData is filled with the stored data included in the snapshot, to reset it once the snapshot is sent.
     */
    QJsonObject buildSnapshot( QVariantMap &sentData );

    void checkConnectivity();
    bool isEnabled() const;

    //! Returns a map with every key of the snapshot set to its default value, so all keys are always present
    QVariantMap emptyUsageDataMap() const;

    //! Returns the highest role in the downloaded projects
    QString projectHighestRole() const;

    /**
     * Returns the highest of the project roles, empty when there is none.
     * An unknown role is returned only when there is no known role, so a role added on the server is still reported.
     */
    static QString highestRole( const QStringList &roles );

    QPointer<AppSettings> mAppSettings;
    QPointer<LocalProjectsManager> mLocalProjectsManager;
    QPointer<MerginApi> mMerginApi;

    QTimer mPingTimer;
    QTimer mSnapshotTimer;
    QElapsedTimer mProjectLoadTimer;
    bool mSnapshotInFlight = false; // from requesting the workspace service details until the snapshot is sent
    bool mFetchingServiceDetails = false;
    bool mSnapshotDiscarded = false; // the user opted out while the snapshot was in flight, its result must not touch the new data
    QVariantMap mSentData; // data of the snapshot in flight, to reset it once the snapshot is sent

    inline static UsageReportController *sInstance = nullptr;

    friend class TestUsageReportController;
};

#endif // USAGEREPORTCONTROLLER_H
