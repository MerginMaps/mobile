/***************************************************************************
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 2 of the License, or     *
 *   (at your option) any later version.                                   *
 *                                                                         *
 ***************************************************************************/

#include "merginapi.h"
#include "synchronizationerror.h"

#include <QtNetwork>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QDate>
#include <QByteArray>
#include <QSet>
#include <QUuid>
#include <QtMath>
#include <QElapsedTimer>
#include <QDesktopServices>
#ifdef MOBILE_OS
#include <QOAuthUriSchemeReplyHandler>
#else
#include <QOAuthHttpServerReplyHandler>
#endif

#include "projectchecksumcache.h"
#include "coreutils.h"
#include "geodiffutils.h"
#include "localprojectsmanager.h"
#include "merginerrortypes.h"

#include <geodiff.h>

const QString MerginApi::sMetadataFile = QStringLiteral( "/.mergin/mergin.json" );
const QString MerginApi::sMetadataFolder = QStringLiteral( ".mergin" );
const QString MerginApi::sSelectiveSyncConfigFile = QStringLiteral( "mergin-config.json" );
const QString MerginApi::sIgnoreSelectiveSyncFileFlag = QStringLiteral( ".mergin/selective-sync.ignore" );
const QString MerginApi::sDefaultApiRoot = QStringLiteral( "https://app.merginmaps.com" );
const QString MerginApi::sDefaultReportLogUrl =  QStringLiteral( "https://api.merginmaps.com/logs" );
const QSet<QString> MerginApi::sIgnoreExtensions = QSet<QString>() << "gpkg-shm" << "gpkg-wal" << "qgs~" << "qgz~" << "pyc" << "swap";
const QSet<QString> MerginApi::sIgnoreImageExtensions = QSet<QString>() << "jpg" << "jpeg" << "png";
const QSet<QString> MerginApi::sIgnoreFiles = QSet<QString>() << "mergin.json" << ".DS_Store";
const int MerginApi::UPLOAD_CHUNK_SIZE = 10 * 1024 * 1024; // Should be the same as on the server
const QString MerginApi::sTempChunkId = QStringLiteral( "temp_chunk_id" );
const qint64 MerginApi::MAX_UPLOAD_MEDIA_SIZE = 10 * qPow( 1024LL, 3LL );
const qint64 MerginApi::MAX_UPLOAD_VERSIONED_SIZE = 5 * qPow( 1024LL, 3LL );
constexpr int MerginApi::MAX_UPLOAD_CHANGES = 100;
const QString MerginApi::sSyncCanceledMessage = QObject::tr( "Synchronisation canceled" );
#ifdef MOBILE_OS
const QString MerginApi::CALLBACK_URL = QStringLiteral( "https://hello.merginmaps.com/mobile/sso-redirect" );
#else
// We use QHostAddress::Null so that LocalHost is used and if that fails try LocalHostIPv6
// see https://doc.qt.io/qt-6/qoauthhttpserverreplyhandler.html#listen
const QHostAddress MerginApi::OAUTH2_LISTEN_ADDRESS = QHostAddress::Null;
constexpr int MerginApi::OAUTH2_LISTEN_PORT = 10042;
#endif

static MerginFile findFile( const QString &filePath, const QList<MerginFile> &files )
{
  for ( const MerginFile &merginFile : files )
  {
    if ( merginFile.path == filePath )
      return merginFile;
  }
  CoreUtils::log( QStringLiteral( "MerginFile" ), QStringLiteral( "requested findFile() for non-existant file: %1" ).arg( filePath ) );
  return MerginFile();
}

MerginApi::MerginApi( LocalProjectsManager &localProjects, QObject *parent )
  : QObject( parent )
  , mLocalProjects( localProjects )
  , mDataDir( localProjects.dataDir() )
  , mUserInfo( new MerginUserInfo )
  , mWorkspaceInfo( new MerginWorkspaceInfo )
  , mSubscriptionInfo( new MerginSubscriptionInfo )
  , mUserAuth( new MerginUserAuth )
  , mManager( new QNetworkAccessManager( this ) )
{
  // set transfer timeout (30s) for network manager, so there isn't endless hang in offline mode
  mManager->setTransferTimeout();

  // load cached data if there are any
  QSettings cache;
  if ( cache.contains( QStringLiteral( "Input/apiRoot" ) ) )
  {
    loadCache();
  }
  else
  {
    // set default api root
    setApiRoot( defaultApiRoot() );
  }

  qRegisterMetaType<Transactions>();

  QObject::connect( this, &MerginApi::authChanged, this, &MerginApi::saveAuthData );
  QObject::connect( this, &MerginApi::apiRootChanged, this, &MerginApi::pingMergin );
  QObject::connect( this, &MerginApi::apiRootChanged, this, &MerginApi::getServerConfig );
  QObject::connect( this, &MerginApi::pingMerginFinished, this, &MerginApi::checkMerginVersion );
  QObject::connect( this, &MerginApi::workspaceCreated, this, &MerginApi::getUserInfo );
  QObject::connect( this, &MerginApi::serverTypeChanged, this, [this]()
  {
    if ( mUserAuth->hasAuthData() )
    {
      // do not call /user/profile when user just logged out
      getUserInfo();
    }
  } );
  QObject::connect( this, &MerginApi::processInvitationFinished, this, &MerginApi::getUserInfo );
  QObject::connect( this, &MerginApi::getWorkspaceInfoFinished, this, &MerginApi::getServiceInfo );
  QObject::connect( mUserInfo, &MerginUserInfo::userInfoChanged, this, &MerginApi::userInfoChanged );
  QObject::connect( mUserInfo, &MerginUserInfo::activeWorkspaceChanged, this, &MerginApi::activeWorkspaceChanged );
  QObject::connect( mUserInfo, &MerginUserInfo::activeWorkspaceChanged, this, &MerginApi::getWorkspaceInfo );
  QObject::connect( mUserInfo, &MerginUserInfo::hasWorkspacesChanged, this, &MerginApi::hasWorkspacesChanged );
  QObject::connect( mSubscriptionInfo, &MerginSubscriptionInfo::subscriptionInfoChanged, this, &MerginApi::subscriptionInfoChanged );
  QObject::connect( mSubscriptionInfo, &MerginSubscriptionInfo::planProductIdChanged, this, &MerginApi::onPlanProductIdChanged );
  QObject::connect( mUserAuth, &MerginUserAuth::authChanged, this, &MerginApi::authChanged );
  QObject::connect( mUserAuth, &MerginUserAuth::authChanged, this, [this]()
  {
    if ( mUserAuth->hasValidToken() )
    {
      // do not call /user/profile when user just logged out
      getUserInfo();
    }
  } );

#ifndef QT_NO_SSL
  QObject::connect( mManager, &QNetworkAccessManager::sslErrors, this, []( const QNetworkReply * reply, const QList<QSslError> &errors )
  {
    CoreUtils::log( QStringLiteral( "SSL error" ), QStringLiteral( "URL attempting to access: " ) + reply->url().toString() );
    for ( const auto &error : errors )
    {
      CoreUtils::log( QStringLiteral( "SSL error" ), QStringLiteral( "Error Description:" ) + error.errorString() );
    }
  } );
#endif

  //
  // check if the cache is up to date:
  //  - server url and type
  //  - user auth and info
  //  - workspace info
  //

  getServerConfig();
  pingMergin();

  if ( mUserAuth->hasAuthData() )
  {
    QObject::connect( this, &MerginApi::pingMerginFinished, this, &MerginApi::getUserInfo, Qt::SingleShotConnection );
    QObject::connect( this, &MerginApi::userInfoReplyFinished, this, &MerginApi::getWorkspaceInfo, Qt::SingleShotConnection );
  }
}

void MerginApi::loadCache()
{
  QSettings settings;
  setApiRoot( settings.value( QStringLiteral( "Input/apiRoot" ) ).toString() );
  int serverType = settings.value( QStringLiteral( "Input/serverType" ) ).toInt();

  mServerType = static_cast<MerginServerType::ServerType>( serverType );

  mUserAuth->loadData();
  mUserInfo->loadData();
}

MerginUserAuth *MerginApi::userAuth() const
{
  return mUserAuth;
}

MerginUserInfo *MerginApi::userInfo() const
{
  return mUserInfo;
}

MerginWorkspaceInfo *MerginApi::workspaceInfo() const
{
  return mWorkspaceInfo;
}

MerginSubscriptionInfo *MerginApi::subscriptionInfo() const
{
  return mSubscriptionInfo;
}

bool MerginApi::pushProject( const QString &projectNamespace, const QString &projectName, bool isInitialPush )
{
  QString projectFullName = getFullProjectName( projectNamespace, projectName );

  Q_ASSERT( !mTransactionalStatus.contains( projectFullName ) );

  CoreUtils::log( "push " + projectFullName, "### Starting ###" );

  if ( mPushVersion == MerginServerType::syncTransactionVersion::v2 )
  {
    CoreUtils::log( "push " + projectFullName, "Using v2 push API" );
  }
  else
  {
    CoreUtils::log( "push " + projectFullName, "Using v1 push API" );
  }

  TransactionStatus transaction;
  transaction.isInitialPush = isInitialPush;
  transaction.type = TransactionStatus::Push;

  if ( mPushVersion == MerginServerType::syncTransactionVersion::v1 )
  {
    //
    // In v1 push we always need to be on the latest version before the upload starts.
    // So we first request project info and then check if we need to pull first.
    //

    // TODO: we can get rid of this project info request when the sync loop is implemented

    QNetworkReply *reply = getProjectInfo( projectFullName );

    if ( reply )
    {
      transaction.replyPushProjectInfo = reply;
      connect( reply, &QNetworkReply::finished, this, &MerginApi::pushInfoReplyFinished );
    }
    else
    {
      // TODO: error handling - let user know there is no internet connection
      CoreUtils::log( "push " + projectFullName, QStringLiteral( "FAILED to create project info request!" ) );
      return false;
    }

    mTransactionalStatus.insert( projectFullName, transaction );
    CoreUtils::log( "push " + projectFullName, QStringLiteral( "Requesting project info: " ) + reply->request().url().toString() );

    return true;
  }
  else
  {
    //
    // In v2 push we don't need to be on the latest version before the upload starts.
    // We rely on the sync manager to always call PULL before PUSH.
    //

    LocalProject projectInfo = mLocalProjects.projectFromMerginName( projectFullName );
    transaction.projectDir = projectInfo.projectDir;
    Q_ASSERT( !transaction.projectDir.isEmpty() );

    if ( isInitialPush )
    {
      // We do not know the project ID because project creation API
      // does not send it out ATM, we need to find the project and parse the project ID

      // NOTE: this is a workaround until server is fixed...
      QNetworkReply *reply = getProjectInfo( projectFullName, mUserAuth->hasAuthData() );

      if ( !reply )
      {
        return false;
      }

      CoreUtils::log( QStringLiteral( "Project id lookup" ), QStringLiteral( "Looking for ID of the freshly baked project - %1" ).arg( projectFullName ) );

      mTransactionalStatus.insert( projectFullName, transaction );

      connect( reply, &QNetworkReply::finished, this, [this, projectFullName]()
      {

        QNetworkReply *r = qobject_cast<QNetworkReply *>( sender() );
        Q_ASSERT( r );

        if ( r->error() == QNetworkReply::NoError )
        {
          const QByteArray data = r->readAll();

          const MerginProjectMetadata projectMetadata = MerginProjectMetadata::fromJson( data );

          mTransactionalStatus[projectFullName].projectId = projectMetadata.id;
          mTransactionalStatus[projectFullName].version = 0;
          CoreUtils::log( "Project id lookup", QStringLiteral( "Found the project! ID: %1" ).arg( projectMetadata.id ) );

          preparePushPayload( projectFullName );
        }
        else
        {
          CoreUtils::log( "Project id lookup", QStringLiteral( "Error occured, finito." ) );
        }

        r->deleteLater();
        return;
      } );
    }
    else
    {
      transaction.version = projectInfo.localVersion;

      mTransactionalStatus.insert( projectFullName, transaction );

      preparePushPayload( projectFullName );
    }
  }

  return true;
}

void MerginApi::pushInfoReplyFinished()
{
  QNetworkReply *r = qobject_cast<QNetworkReply *>( sender() );
  Q_ASSERT( r );

  QString projectFullName = r->request().attribute( static_cast<QNetworkRequest::Attribute>( AttrProjectFullName ) ).toString();

  Q_ASSERT( mTransactionalStatus.contains( projectFullName ) );
  TransactionStatus &transaction = mTransactionalStatus[projectFullName];
  Q_ASSERT( r == transaction.replyPushProjectInfo );

  if ( r->error() == QNetworkReply::NoError )
  {
    QString url = r->url().toString();
    CoreUtils::log( "push " + projectFullName, QStringLiteral( "Downloaded project info." ) );
    const QByteArray data = r->readAll();

    transaction.replyPushProjectInfo->deleteLater();
    transaction.replyPushProjectInfo = nullptr;

    const LocalProject projectInfo = mLocalProjects.projectFromMerginName( projectFullName );
    transaction.projectDir = projectInfo.projectDir;
    Q_ASSERT( !transaction.projectDir.isEmpty() );

    transaction.projectMetadata = data;
    const MerginProjectMetadata projectMetadata = MerginProjectMetadata::fromJson( data );
    transaction.version = projectMetadata.version;
    transaction.projectId = projectMetadata.id;

    preparePushPayload( projectFullName );
  }
  else
  {
    QString serverMsg;
    QString serverErrorCode;

    if ( r->error() == QNetworkReply::OperationCanceledError )
    {
      serverMsg = sSyncCanceledMessage;
    }
    else
    {
      const QByteArray data = r->readAll();
      serverMsg = extractServerErrorMsg( data );
      serverErrorCode = extractServerErrorCode( data );
    }

    QString message = QStringLiteral( "Network API error: %1(): %2" ).arg( QStringLiteral( "projectInfo" ), r->errorString() );
    CoreUtils::log( "push " + projectFullName, QStringLiteral( "FAILED - %1" ).arg( message ) );

    const int httpCode = r->attribute( QNetworkRequest::HttpStatusCodeAttribute ).toInt();
    emit networkErrorOccurred( serverMsg, QStringLiteral( "Mergin API error: pushInfo" ), httpCode, projectFullName, serverErrorCode );

    transaction.replyPushProjectInfo->deleteLater();
    transaction.replyPushProjectInfo = nullptr;

    finishTransaction( projectFullName, false );
  }
}

void MerginApi::preparePushPayload( const QString &projectFullName )
{
  Q_ASSERT( mTransactionalStatus.contains( projectFullName ) );
  TransactionStatus &transaction = mTransactionalStatus[projectFullName];

  LocalProject projectInfo = mLocalProjects.projectFromMerginName( projectFullName );
  transaction.projectDir = projectInfo.projectDir;
  Q_ASSERT( !transaction.projectDir.isEmpty() );

  QList<MerginFile> localFiles = getLocalProjectFiles( transaction.projectDir + "/" );
  MerginProjectMetadata oldServerProject = MerginProjectMetadata::fromCachedJson( transaction.projectDir + "/" + sMetadataFile );

  if ( transaction.projectId.isEmpty() && !oldServerProject.id.isEmpty() )
  {
    transaction.projectId = oldServerProject.id;
  }

  CoreUtils::log( "push " + projectFullName, "Project ID: " + transaction.projectId );
  Q_ASSERT( !transaction.projectId.isEmpty() );

  // Check if selective sync is ignored or not in this project
  bool selectiveSyncIgnored = QFileInfo::exists( transaction.projectDir + "/" + sIgnoreSelectiveSyncFileFlag );
  if ( selectiveSyncIgnored )
  {
    transaction.ignoreSelectiveSync = true;
  }
  else
  {
    transaction.selectiveSync = SelectiveSyncConfig::fromFile( transaction.projectDir + "/" + MerginApi::sSelectiveSyncConfigFile );
  }

  // Calculate local changes
  ProjectDiff localDiff = compareProjectFiles(
                            oldServerProject.files,
                            oldServerProject.files,
                            localFiles,
                            transaction.projectDir,
                            !transaction.ignoreSelectiveSync,
                            transaction.selectiveSync
                          );

  CoreUtils::log( "push " + projectFullName, localDiff.dump() );

  if ( !transaction.ignoreSelectiveSync && transaction.selectiveSync.isValid && transaction.selectiveSync.enabled )
  {
    const QString sDir = transaction.selectiveSync.dir.isEmpty() ? QStringLiteral( " for entire project" ) : QStringLiteral( ", on path: %1" ).arg( transaction.selectiveSync.dir );
    CoreUtils::log( "push " + projectFullName, QStringLiteral( "Selective sync is enabled%1" ).arg( sDir ) );
  }
  else
  {
    CoreUtils::log( "push " + projectFullName, QStringLiteral( "Selective sync is not enabled in the project" ) );
  }

  if ( !localDiff.remoteAdded.isEmpty() ||
       !localDiff.remoteUpdated.isEmpty() ||
       !localDiff.remoteDeleted.isEmpty() ||
       !localDiff.conflictRemoteAddedLocalAdded.isEmpty() ||
       !localDiff.conflictRemoteDeletedLocalUpdated.isEmpty() ||
       !localDiff.conflictRemoteUpdatedLocalDeleted.isEmpty() ||
       !localDiff.conflictRemoteUpdatedLocalUpdated.isEmpty() )
  {
    CoreUtils::log( "push " + projectFullName, QStringLiteral( "PROBLEM! Detected remote changes when calculating local changes" ) );
    // What to do here?
  }

  int fileCounter = 0;

  for ( auto filePath = localDiff.localAdded.begin(); filePath != localDiff.localAdded.end(); )
  {
    if ( fileCounter >= MAX_UPLOAD_CHANGES )
    {
      CoreUtils::log( "push " + projectFullName, QStringLiteral( "Maximum amount of changed files reached, push will be split to multiple versions" ) );
      // remove remaining items of localDiff.localAdded
      while ( filePath != localDiff.localAdded.end() )
      {
        filePath = localDiff.localAdded.erase( filePath );
      }
      break;
    }

    MerginFile file = findFile( *filePath, localFiles );

    if ( isFileDiffable( file.path ) && file.size > MAX_UPLOAD_VERSIONED_SIZE )
    {
      CoreUtils::log( "push " + projectFullName, QStringLiteral( "Versionable file \"%1\" exceeded maximum upload size" ).arg( file.path ) );
      filePath = localDiff.localAdded.erase( filePath );
      continue;
    }

    if ( !isFileDiffable( file.path ) && file.size > MAX_UPLOAD_MEDIA_SIZE )
    {
      CoreUtils::log( "push " + projectFullName, QStringLiteral( "Media file \"%1\" exceeded maximum upload size" ).arg( file.path ) );
      filePath = localDiff.localAdded.erase( filePath );
      continue;
    }

    file.chunks = generateChunkIdsForSize( file.size );

    if ( !transaction.ignoreSelectiveSync && *filePath == sSelectiveSyncConfigFile )
    {
      // problem, we changed selective sync config locally, this is undefined and sync must stop
      CoreUtils::log( "push " + projectFullName, QStringLiteral( "PROBLEM! Selective sync config was added locally, this is undefined and might lead to data loss, aborting push..." ) );
      finishTransaction( projectFullName, false );
    }

    transaction.pushChanges.added.append( file );
    fileCounter++;
    ++filePath;
  }

  if ( fileCounter >= MAX_UPLOAD_CHANGES )
  {
    localDiff.localUpdated.clear();
  }

  for ( auto filePath = localDiff.localUpdated.begin(); filePath != localDiff.localUpdated.end(); )
  {
    if ( fileCounter >= MAX_UPLOAD_CHANGES )
    {
      CoreUtils::log( "push " + projectFullName, QStringLiteral( "Maximum amount of changed files reached, push will be split to multiple versions" ) );
      // remove remaining items of localDiff.localUpdated
      while ( filePath != localDiff.localUpdated.end() )
      {
        filePath = localDiff.localUpdated.erase( filePath );
      }
      break;
    }

    MerginFile file = findFile( *filePath, localFiles );

    if ( isFileDiffable( file.path ) && file.size > MAX_UPLOAD_VERSIONED_SIZE )
    {
      CoreUtils::log( "push " + projectFullName, QStringLiteral( "Versionable file \"%1\" exceeded maximum upload size" ).arg( file.path ) );
      filePath = localDiff.localUpdated.erase( filePath );
      continue;
    }

    if ( !isFileDiffable( file.path ) && file.size > MAX_UPLOAD_MEDIA_SIZE )
    {
      CoreUtils::log( "push " + projectFullName, QStringLiteral( "Media file \"%1\" exceeded maximum upload size" ).arg( file.path ) );
      filePath = localDiff.localUpdated.erase( filePath );
      continue;
    }

    file.chunks = generateChunkIdsForSize( file.size );

    if ( isFileDiffable( *filePath ) )
    {
      // try to create a diff
      QString diffName;
      int geodiffRes = GeodiffUtils::createChangeset( transaction.projectDir, *filePath, diffName );
      QString diffPath = transaction.projectDir + "/.mergin/" + diffName;
      QString basePath = transaction.projectDir + "/.mergin/" + *filePath;

      if ( geodiffRes == GEODIFF_SUCCESS )
      {
        QByteArray checksumDiff = CoreUtils::calculateChecksum( diffPath );

        // TODO: this is ugly. our basefile may not need to have the same checksum as the server's
        // basefile (because each of them have applied the diff independently) so we have to fake it
        QByteArray checksumBase = oldServerProject.fileInfo( *filePath ).checksum.toLatin1();

        file.diffName = diffName;
        file.diffChecksum = QString::fromLatin1( checksumDiff.data(), checksumDiff.size() );
        file.diffSize = QFileInfo( diffPath ).size();
        file.diffBaseChecksum = QString::fromLatin1( checksumBase.data(), checksumBase.size() );
        file.chunks = generateChunkIdsForSize( file.diffSize );

        CoreUtils::log( "push " + projectFullName, QString( "Geodiff create changeset on %1 successful: total size %2 bytes" ).arg( *filePath ).arg( file.diffSize ) );
      }
      else
      {
        // TODO: remove the diff file (if exists)
        CoreUtils::log( "push " + projectFullName, QString( "Geodiff create changeset on %1 FAILED with error %2 (will do full upload)" ).arg( *filePath ).arg( geodiffRes ) );
      }
    }

    if ( !transaction.ignoreSelectiveSync && *filePath == sSelectiveSyncConfigFile )
    {
      // problem, we changed selective sync config locally, this is undefined and sync must stop
      CoreUtils::log( "push " + projectFullName, QStringLiteral( "PROBLEM! Selective sync config was updated locally, this is undefined and might lead to data loss, aborting push..." ) );
      finishTransaction( projectFullName, false );
    }

    transaction.pushChanges.updated.append( file );
    fileCounter++;
    ++filePath;
  }

  transaction.diff = localDiff;

  for ( const QString &filePath : std::as_const( transaction.diff.localDeleted ) )
  {
    MerginFile file = findFile( filePath, oldServerProject.files );
    transaction.pushChanges.removed.append( file );
  }

  if ( transaction.pushChanges.added.isEmpty() && transaction.pushChanges.updated.isEmpty() && transaction.pushChanges.removed.isEmpty() )
  {
    CoreUtils::log( "push " + projectFullName, "There are no local changes, stoppping push" );
    finishTransaction( projectFullName, false ); // -- false here intentionally so that stamp does not get overwritten!
    return;
  }

  qint64 totalSize = 0;
  for ( const MerginFile &file : transaction.pushChanges.added )
  {
    totalSize += file.size;
  }

  for ( const MerginFile &file : transaction.pushChanges.updated )
  {
    if ( !file.diffName.isEmpty() )
    {
      totalSize += file.diffSize;
    }
    else
    {
      totalSize += file.size;
    }
  }

  transaction.totalSize = totalSize;
  transaction.pushQueue = transaction.pushChanges.added + transaction.pushChanges.updated;

  CoreUtils::log( "push " + projectFullName, QStringLiteral( "%1 items to upload (total size %2 bytes)" )
                  .arg( transaction.pushQueue.count() ).arg( totalSize ) );


  pushStart( projectFullName );
}

QString MerginApi::listProjects( const QString &searchExpression, const QString &flag, const int page )
{
  bool authorize = flag != "public";

  if ( ( authorize && !validateAuth() ) || mApiVersionStatus != MerginApiStatus::OK )
  {
    emit listProjectsFailed();
    return QString();
  }

  QUrlQuery query;

  if ( flag == "workspace" )
  {
    if ( mUserInfo->activeWorkspaceId() < 0 )
    {
      emit listProjectsFailed();
      return QString();
    }

    query.addQueryItem( "only_namespace", mUserInfo->activeWorkspaceName() );
  }
  else if ( flag == "created" )
  {
    query.addQueryItem( "flag", "created" );
  }
  else if ( flag == "shared" )
  {
    query.addQueryItem( "flag", "shared" );
  }
  else if ( flag == "public" )
  {
    query.addQueryItem( "only_public", "true" );
  }

  if ( !searchExpression.isEmpty() )
  {
    query.addQueryItem( "name", searchExpression.toUtf8().toPercentEncoding() );
  }

  query.addQueryItem( "order_params", QStringLiteral( "namespace_asc,name_asc" ) );

  // Required query parameters
  query.addQueryItem( "page", QString::number( page ) );
  query.addQueryItem( "per_page", QString::number( PROJECT_PER_PAGE ) );

  QUrl url( mApiRoot + QStringLiteral( "/v1/project/paginated" ) );
  url.setQuery( query );

  // Even if the authorization is not required, it can be include to fetch more results
  QNetworkRequest request = getDefaultRequest( mUserAuth->hasAuthData() );
  request.setUrl( url );

  QString requestId = CoreUtils::uuidWithoutBraces( QUuid::createUuid() );

  QNetworkReply *reply = mManager->get( request );
  CoreUtils::log( "list projects", QStringLiteral( "Requesting: " ) + url.toString() );
  connect( reply, &QNetworkReply::finished, this, [this, requestId]()
  {
    this->listProjectsReplyFinished( requestId );
  } );

  return requestId;
}

QString MerginApi::listProjectsByName( const QStringList &projectNames )
{
  if ( mApiVersionStatus != MerginApiStatus::OK )
  {
    emit listProjectsFailed();
    return QLatin1String();
  }

  const int listProjectsByNameApiLimit = 50;
  QStringList projectNamesToRequest( projectNames );

  if ( projectNamesToRequest.count() > listProjectsByNameApiLimit )
  {
    CoreUtils::log( "list projects by name", QStringLiteral( "Too many local projects: " ) + QString::number( projectNames.count(), 'f', 0 ) );
    const int projectsToRemoveCount = projectNames.count() - listProjectsByNameApiLimit;
    QString msg = tr( "Please remove some projects as the app currently\nonly allows up to %1 downloaded projects." ).arg( listProjectsByNameApiLimit );
    notifyInfo( msg );
    projectNamesToRequest.erase( projectNamesToRequest.begin() + listProjectsByNameApiLimit, projectNamesToRequest.end() );
    Q_ASSERT( projectNamesToRequest.count() == listProjectsByNameApiLimit );
  }

  // Authentification is optional in this case, as there might be public projects without the need to be logged in.
  // We only want to include auth token when user is logged in.
  // User's token, however, might have already expired, so let's just refresh it.
  refreshAuthToken();

  // construct JSON body
  QJsonDocument body;
  QJsonObject projects;
  QJsonArray projectsArr = QJsonArray::fromStringList( projectNamesToRequest );

  projects.insert( "projects", projectsArr );
  body.setObject( projects );

  QUrl url( mApiRoot + QStringLiteral( "/v1/project/by_names" ) );

  QNetworkRequest request = getDefaultRequest( true );
  request.setUrl( url );
  request.setRawHeader( "Content-type", "application/json" );

  QString requestId = CoreUtils::uuidWithoutBraces( QUuid::createUuid() );

  QNetworkReply *reply = mManager->post( request, body.toJson() );
  CoreUtils::log( "list projects by name", QStringLiteral( "Requesting: " ) + url.toString() );
  connect( reply, &QNetworkReply::finished, this, [this, requestId]()
  {
    this->listProjectsByNameReplyFinished( requestId );
  } );

  return requestId;
}

void MerginApi::downloadNextItem( const QString &projectFullName )
{
  Q_ASSERT( mTransactionalStatus.contains( projectFullName ) );
  TransactionStatus &transaction = mTransactionalStatus[projectFullName];

  Q_ASSERT( !transaction.downloadQueue.isEmpty() );

  DownloadQueueItem item = transaction.downloadQueue.takeFirst();

  QUrl url( mApiRoot + QStringLiteral( "/v1/project/raw/" ) + projectFullName );
  QUrlQuery query;
  // Handles special chars in a filePath (e.g prevents to convert "+" sign into a space)
  query.addQueryItem( "file", item.filePath.toUtf8().toPercentEncoding() );
  query.addQueryItem( "version", QStringLiteral( "v%1" ).arg( item.version ) );
  if ( item.downloadDiff )
    query.addQueryItem( "diff", "true" );
  url.setQuery( query );

  QNetworkRequest request = getDefaultRequest();
  request.setUrl( url );
  request.setAttribute( static_cast<QNetworkRequest::Attribute>( AttrProjectFullName ), projectFullName );
  request.setAttribute( static_cast<QNetworkRequest::Attribute>( AttrTempFileName ), item.tempFileName );

  QString range;
  if ( item.rangeFrom != -1 && item.rangeTo != -1 )
  {
    range = QStringLiteral( "bytes=%1-%2" ).arg( item.rangeFrom ).arg( item.rangeTo );
    request.setRawHeader( "Range", range.toUtf8() );
  }

  QNetworkReply *reply = mManager->get( request );
  connect( reply, &QNetworkReply::finished, this, [this, item]()
  {
    downloadItemReplyFinished( item );
  } );

  transaction.replyPullItems.insert( reply );

  CoreUtils::log( "pull " + projectFullName, QStringLiteral( "Requesting item: " ) + url.toString() +
                  ( !range.isEmpty() ? " Range: " + range : QString() ) );
}

void MerginApi::removeProjectsTempFolder( const QString &projectNamespace, const QString &projectName )
{
  if ( projectNamespace.isEmpty() || projectName.isEmpty() )
    return; // otherwise we could remove enitre users temp or entire .temp

  QString path = getTempProjectDir( getFullProjectName( projectNamespace, projectName ) );
  QDir( path ).removeRecursively();
}

QNetworkRequest MerginApi::getDefaultRequest( const bool withAuth ) const
{
  QNetworkRequest request;
  const QString info = CoreUtils::appInfo();
  request.setRawHeader( "User-Agent", QByteArray( info.toUtf8() ) );
  const QString deviceId = CoreUtils::deviceUuid();
  request.setRawHeader( "X-Device-Id", QByteArray( deviceId.toUtf8() ) );
  if ( withAuth )
  {
    request.setRawHeader( "Authorization", QByteArray( "Bearer " + mUserAuth->authToken() ) );
  }

  return request;
}

bool MerginApi::projectFileHasBeenUpdated( const ProjectDiff &diff )
{
  for ( QString filePath : diff.remoteAdded )
  {
    if ( CoreUtils::hasProjectFileExtension( filePath ) )
      return true;
  }

  for ( QString filePath : diff.remoteUpdated )
  {
    if ( CoreUtils::hasProjectFileExtension( filePath ) )
      return true;
  }

  return false;
}

bool MerginApi::authConfigurationHasChanged( const ProjectDiff &diff )
{
  for ( QString filePath : diff.remoteAdded )
  {
    if ( CoreUtils::isAuthConfigFile( filePath ) )
      return true;
  }

  for ( QString filePath : diff.remoteUpdated )
  {
    if ( CoreUtils::isAuthConfigFile( filePath ) )
      return true;
  }

  for ( QString filePath : diff.remoteDeleted )
  {
    if ( CoreUtils::isAuthConfigFile( filePath ) )
      return true;
  }

  return false;
}

bool MerginApi::apiSupportsSubscriptions() const
{
  return mApiSupportsSubscriptions;
}

void MerginApi::setApiSupportsSubscriptions( bool apiSupportsSubscriptions )
{
  if ( mApiSupportsSubscriptions != apiSupportsSubscriptions )
  {
    mApiSupportsSubscriptions = apiSupportsSubscriptions;
    emit apiSupportsSubscriptionsChanged();
  }
}

#if !defined(USE_MERGIN_DUMMY_API_KEY)
#include "merginsecrets.cpp"
#endif

QString MerginApi::getApiKey( const QString &serverName )
{
#if defined(USE_MERGIN_DUMMY_API_KEY)
  Q_UNUSED( serverName );
#else
  QString secretKey = __getSecretApiKey( serverName );
  if ( !secretKey.isEmpty() )
    return secretKey;
#endif
  return "not-secret-key";
}

void MerginApi::downloadItemReplyFinished( DownloadQueueItem item )
{
  QNetworkReply *r = qobject_cast<QNetworkReply *>( sender() );
  Q_ASSERT( r );
  QString projectFullName = r->request().attribute( static_cast<QNetworkRequest::Attribute>( AttrProjectFullName ) ).toString();
  QString tempFileName = r->request().attribute( static_cast<QNetworkRequest::Attribute>( AttrTempFileName ) ).toString();
  Q_ASSERT( mTransactionalStatus.contains( projectFullName ) );
  TransactionStatus &transaction = mTransactionalStatus[projectFullName];
  Q_ASSERT( transaction.replyPullItems.contains( r ) );

  if ( r->error() == QNetworkReply::NoError )
  {
    QByteArray data = r->readAll();
    CoreUtils::log( "pull " + projectFullName, QStringLiteral( "Downloaded item (%1 bytes)" ).arg( data.size() ) );
    QString tempFolder = getTempProjectDir( projectFullName );
    QString tempFilePath = tempFolder + "/" + tempFileName;
    createPathIfNotExists( tempFilePath );
    // save to a tmp file, assemble at the end
    QFile file( tempFilePath );
    if ( file.open( QIODevice::WriteOnly ) )
    {
      file.write( data );
      file.close();
    }
    else
    {
      CoreUtils::log( "pull " + projectFullName, "Failed to open for writing: " + file.fileName() );
    }
    transaction.transferedSize += data.size();
    emit syncProjectStatusChanged( projectFullName, transaction.transferedSize / transaction.totalSize );
    transaction.replyPullItems.remove( r );

    r->deleteLater();

    if ( !transaction.downloadQueue.isEmpty() )
    {
      // one request finished, let's start another one
      downloadNextItem( projectFullName );
    }

    else if ( transaction.replyPullItems.isEmpty() )
    {
      // nothing else to download and all requests are finished, we're done
      finalizeProjectPull( projectFullName );
    }
    else
    {
      // no more requests to start, but there are pending requests - let's do nothing and wait
    }
  }
  else if ( transaction.retryCount < transaction.MAX_RETRY_COUNT && isRetryableNetworkError( r ) )
  {
    transaction.retryCount++;
    transaction.downloadQueue.append( item );

    CoreUtils::log( "pull " + projectFullName, QStringLiteral( "Retrying download (attempt %1 of %2)" ).arg( transaction.retryCount )
                    .arg( transaction.MAX_RETRY_COUNT ) );

    downloadNextItem( projectFullName );

    emit downloadItemRetried( projectFullName, transaction.retryCount );
    transaction.replyPullItems.remove( r );
    r->deleteLater();
  }
  else
  {
    const QByteArray data = r->readAll();
    QString serverMsg = extractServerErrorMsg( data );
    if ( serverMsg.isEmpty() )
    {
      if ( r->error() == QNetworkReply::OperationCanceledError )
        serverMsg = sSyncCanceledMessage;
      else
        serverMsg = r->errorString();
    }
    CoreUtils::log( "pull " + projectFullName, QStringLiteral( "FAILED - %1. %2" ).arg( r->errorString(), serverMsg ) );
    transaction.replyPullItems.remove( r );
    r->deleteLater();
    if ( !transaction.pullItemsAborting )
    {
      // the first failed request will abort all the other pending requests too, and finish pull with error
      abortPullItems( projectFullName );
      // signal a networking error - we may retry
      const int httpCode = r->attribute( QNetworkRequest::HttpStatusCodeAttribute ).toInt();
      const QString serverErrorCode = extractServerErrorCode( data );
      emit networkErrorOccurred( serverMsg, QStringLiteral( "Mergin API error: downloadFile" ), httpCode, projectFullName, serverErrorCode );
    }
    else
    {
      // do nothing more: we are already aborting requests and handling finalization in abortPullItems()
    }
  }
}

void MerginApi::abortPullItems( const QString &projectFullName )
{
  Q_ASSERT( mTransactionalStatus.contains( projectFullName ) );
  TransactionStatus &transaction = mTransactionalStatus[projectFullName];

  transaction.pullItemsAborting = true;

  CoreUtils::log( "pull " + projectFullName, QStringLiteral( "Aborting pending downloads" ) );
  for ( QNetworkReply *r : transaction.replyPullItems )
    r->abort();  // abort will trigger downloadItemReplyFinished slot

  // get rid of the temporary download dir where we may have left some downloaded files
  QDir( getTempProjectDir( projectFullName ) ).removeRecursively();

  if ( transaction.firstTimeDownload )
  {
    Q_ASSERT( !transaction.projectDir.isEmpty() );
    QDir( transaction.projectDir ).removeRecursively();
  }

  finishTransaction( projectFullName, false );
}

void MerginApi::cacheSelectiveSyncConfig()
{
  QNetworkReply *r = qobject_cast<QNetworkReply *>( sender() );
  Q_ASSERT( r );

  QString projectFullName = r->request().attribute( static_cast<QNetworkRequest::Attribute>( AttrProjectFullName ) ).toString();

  Q_ASSERT( mTransactionalStatus.contains( projectFullName ) );
  TransactionStatus &transaction = mTransactionalStatus[projectFullName];
  Q_ASSERT( r == transaction.replyPullServerConfig );

  if ( r->error() == QNetworkReply::NoError )
  {
    QByteArray data = r->readAll();

    CoreUtils::log( "pull " + projectFullName, QStringLiteral( "Downloaded selective sync config (%1 bytes)" ).arg( data.size() ) );
    transaction.selectiveSync = SelectiveSyncConfig::fromJson( data );

    transaction.replyPullServerConfig->deleteLater();
    transaction.replyPullServerConfig = nullptr;

    prepareSelectiveSyncConfig( projectFullName, true );
  }
  else
  {
    const QByteArray data = r->readAll();
    QString serverMsg = extractServerErrorMsg( data );
    if ( serverMsg.isEmpty() )
    {
      serverMsg = r->errorString();
    }
    CoreUtils::log( "pull " + projectFullName, QStringLiteral( "Failed to cache selective sync config - %1. %2" ).arg( r->errorString(), serverMsg ) );

    transaction.replyPullServerConfig->deleteLater();
    transaction.replyPullServerConfig = nullptr;

    // get rid of the temporary download dir where we may have left some downloaded files
    CoreUtils::removeDir( getTempProjectDir( projectFullName ) );

    if ( transaction.firstTimeDownload )
    {
      CoreUtils::removeDir( transaction.projectDir );
    }

    const int httpCode = r->attribute( QNetworkRequest::HttpStatusCodeAttribute ).toInt();
    const QString serverErrorCode = extractServerErrorCode( data );
    emit networkErrorOccurred( serverMsg, QStringLiteral( "Mergin API error: downloadFile" ), httpCode, projectFullName, serverErrorCode );

    finishTransaction( projectFullName, false );
  }
}


void MerginApi::pushFile( const QString &projectFullName, MerginFile file, int chunkNo )
{
  if ( !validateAuth() || mApiVersionStatus != MerginApiStatus::OK )
  {
    return;
  }

  Q_ASSERT( mTransactionalStatus.contains( projectFullName ) );
  TransactionStatus &transaction = mTransactionalStatus[projectFullName];

  QString filePath;
  if ( file.diffName.isEmpty() )
  {
    filePath = transaction.projectDir + "/" + file.path;
  }
  else // use diff file instead of full file
  {
    filePath = transaction.projectDir + "/.mergin/" + file.diffName;
  }

  QFile f( filePath );
  QByteArray data;

  if ( f.open( QIODevice::ReadOnly ) )
  {
    f.seek( chunkNo * UPLOAD_CHUNK_SIZE );
    data = f.read( UPLOAD_CHUNK_SIZE );
  }

  const QString chunkID = file.chunks.at( chunkNo );

  QNetworkRequest request = getDefaultRequest();

  if ( mPushVersion == MerginServerType::syncTransactionVersion::v2 )
  {
    Q_ASSERT( chunkID == sTempChunkId );
    const QUrl url( mApiRoot + QStringLiteral( "/v2/projects/%1/chunks" ).arg( transaction.projectId ) );
    request.setUrl( url );
  }
  else // v1 push
  {
    QUrl url( mApiRoot + QStringLiteral( "/v1/project/push/chunk/%1/%2" ).arg( transaction.transactionUUID, chunkID ) );
    request.setUrl( url );
  }

  request.setRawHeader( "Content-Type", "application/octet-stream" );
  request.setAttribute( static_cast<QNetworkRequest::Attribute>( AttrProjectFullName ), projectFullName );
  request.setAttribute( static_cast<QNetworkRequest::Attribute>( AttrChunkNo ), chunkNo );
  request.setAttribute( static_cast<QNetworkRequest::Attribute>( AttrChunkSize ), QVariant::fromValue<qint64>( data.size() ) );

  Q_ASSERT( !transaction.replyPushFile );
  transaction.replyPushFile = mManager->post( request, data );

  CoreUtils::log( "push " + projectFullName, QStringLiteral( "Uploading file: %1, chunk: %2/%3" ).arg( file.path ).arg( chunkNo + 1 ).arg( file.chunks.count() ) );

  if ( mPushVersion == MerginServerType::syncTransactionVersion::v2 )
  {
    connect( transaction.replyPushFile, &QNetworkReply::finished, this, &MerginApi::pushV2FileReplyFinished );
  }
  else
  {
    connect( transaction.replyPushFile, &QNetworkReply::finished, this, &MerginApi::pushFileReplyFinished );
    CoreUtils::log( "push " + projectFullName, QStringLiteral( "Upload URL: " ) + request.url().toString() );
  }
}

void MerginApi::pushStart( const QString &projectFullName )
{
  if ( !validateAuth() || mApiVersionStatus != MerginApiStatus::OK )
  {
    return;
  }

  Q_ASSERT( mTransactionalStatus.contains( projectFullName ) );
  TransactionStatus &transaction = mTransactionalStatus[projectFullName];

  //
  // prepare the request JSON body:
  //
  // "changes": {
  //   "added": [...],
  //   "updated": [...],
  //   "removed": [...],
  // }
  //

  QJsonArray added = prepareUploadChangesJSON( transaction.pushChanges.added );
  QJsonArray modified = prepareUploadChangesJSON( transaction.pushChanges.updated );
  QJsonArray removed = prepareUploadChangesJSON( transaction.pushChanges.removed );

  QJsonObject changes;
  changes.insert( "added", added );
  changes.insert( "updated", modified );
  changes.insert( "removed", removed );

  if ( mPushVersion == MerginServerType::syncTransactionVersion::v1 )
  {
    changes.insert( "renamed", QJsonArray() ); // todo: drop?
  }

  QJsonObject json;
  json.insert( QStringLiteral( "changes" ), changes );
  json.insert( QStringLiteral( "version" ), QString( "v%1" ).arg( transaction.version ) );

  if ( mPushVersion == MerginServerType::syncTransactionVersion::v2 )
  {
    json.insert( QStringLiteral( "check_only" ), true );
  }

  QJsonDocument jsonDoc;
  jsonDoc.setObject( json );

  QNetworkRequest request = getDefaultRequest();

  if ( mPushVersion == MerginServerType::syncTransactionVersion::v2 )
  {
    const QUrl url( mApiRoot + QStringLiteral( "/v2/projects/%1/versions" ).arg( transaction.projectId ) );
    request.setUrl( url );
  }
  else // if ( useV1push )
  {
    QUrl url( mApiRoot + QStringLiteral( "/v1/project/push/%1" ).arg( projectFullName ) );
    request.setUrl( url );
  }

  request.setRawHeader( "Content-Type", "application/json" );
  request.setAttribute( static_cast<QNetworkRequest::Attribute>( AttrProjectFullName ), projectFullName );

  Q_ASSERT( !transaction.replyPushStart );
  transaction.replyPushStart = mManager->post( request, jsonDoc.toJson( QJsonDocument::Compact ) );

  if ( mPushVersion == MerginServerType::syncTransactionVersion::v2 )
  {
    connect( transaction.replyPushStart, &QNetworkReply::finished, this, &MerginApi::pushStartV2ReplyFinished );
    CoreUtils::log( "push " + projectFullName, QStringLiteral( "Starting push check request: " ) + request.url().toString() );
  }
  else
  {
    connect( transaction.replyPushStart, &QNetworkReply::finished, this, &MerginApi::pushStartReplyFinished );
    CoreUtils::log( "push " + projectFullName, QStringLiteral( "Starting push request: " ) + request.url().toString() );
  }
}

void MerginApi::cancelPush( const QString &projectFullName )
{
  if ( !validateAuth() || mApiVersionStatus != MerginApiStatus::OK )
  {
    return;
  }

  if ( !mTransactionalStatus.contains( projectFullName ) )
    return;

  CoreUtils::log( "push " + projectFullName, QStringLiteral( "User requested cancel" ) );

  TransactionStatus &transaction = mTransactionalStatus[projectFullName];

  // There is an open transaction, abort it followed by calling cancelUpload again.
  if ( transaction.replyPushProjectInfo )
  {
    CoreUtils::log( "push " + projectFullName, QStringLiteral( "Aborting project info request" ) );
    transaction.replyPushProjectInfo->abort();  // will trigger uploadInfoReplyFinished slot and emit sync finished
  }
  else if ( transaction.replyPushStart )
  {
    CoreUtils::log( "push " + projectFullName, QStringLiteral( "Aborting upload start" ) );
    transaction.replyPushStart->abort();  // will trigger uploadStartReplyFinished slot and emit sync finished
  }
  else if ( transaction.replyPushFile )
  {
    QString transactionUUID = transaction.transactionUUID;  // copy transaction uuid as the transaction object will be gone after abort
    CoreUtils::log( "push " + projectFullName, QStringLiteral( "Aborting upload file" ) );
    transaction.replyPushFile->abort();  // will trigger pushFileReplyFinished slot and emit sync finished

    // server using v1 push needs to get cancel the transaction request
    if ( mPushVersion == MerginServerType::syncTransactionVersion::v1 )
    {
      sendPushCancelRequest( projectFullName, transactionUUID );
    }
  }
  else if ( transaction.replyPushFinish )
  {
    if ( mPushVersion == MerginServerType::syncTransactionVersion::v1 )
    {
      const QString transactionUUID = transaction.transactionUUID;  // copy transaction uuid as the transaction object will be gone after abort
      CoreUtils::log( "push " + projectFullName, QStringLiteral( "Aborting upload finish" ) );
      transaction.replyPushFinish->abort();  // will trigger pushFinishReplyFinished slot and emit sync finished

      sendPushCancelRequest( projectFullName, transactionUUID );
    }
  }
  else
  {
    Q_ASSERT( false );  // unexpected state
  }
}


void MerginApi::sendPushCancelRequest( const QString &projectFullName, const QString &transactionUUID )
{
  QNetworkRequest request = getDefaultRequest();
  QUrl url( mApiRoot + QStringLiteral( "/v1/project/push/cancel/%1" ).arg( transactionUUID ) );
  request.setUrl( url );
  request.setRawHeader( "Content-Type", "application/json" );
  request.setAttribute( static_cast<QNetworkRequest::Attribute>( AttrProjectFullName ), projectFullName );

  QNetworkReply *reply = mManager->post( request, QByteArray() );
  connect( reply, &QNetworkReply::finished, this, &MerginApi::pushCancelReplyFinished );
  CoreUtils::log( "push " + projectFullName, QStringLiteral( "Requesting upload transaction cancel: " ) + url.toString() );
}

void MerginApi::cancelPull( const QString &projectFullName )
{
  if ( !mTransactionalStatus.contains( projectFullName ) )
    return;

  CoreUtils::log( "pull " + projectFullName, QStringLiteral( "User requested cancel" ) );

  TransactionStatus &transaction = mTransactionalStatus[projectFullName];

  if ( transaction.replyPullProjectInfo )
  {
    // we're still fetching project info
    CoreUtils::log( "pull " + projectFullName, QStringLiteral( "Aborting project info request" ) );
    transaction.replyPullProjectInfo->abort();  // abort will trigger pullInfoReplyFinished() slot
  }
  else if ( transaction.replyPullServerConfig )
  {
    // we're getting server config info
    CoreUtils::log( "pull " + projectFullName, QStringLiteral( "Aborting server config download" ) );
    transaction.replyPullServerConfig->abort();  // abort will trigger cacheServerConfig slot
  }
  else if ( !transaction.replyPullItems.isEmpty() )
  {
    // we're already downloading some files
    abortPullItems( projectFullName );
  }
  else
  {
    Q_ASSERT( false );  // unexpected state
  }
}

void MerginApi::pushFinish( const QString &projectFullName, const QString &transactionUUID )
{
  if ( !validateAuth() || mApiVersionStatus != MerginApiStatus::OK )
  {
    return;
  }

  Q_ASSERT( mTransactionalStatus.contains( projectFullName ) );
  TransactionStatus &transaction = mTransactionalStatus[projectFullName];

  QNetworkRequest request = getDefaultRequest();
  QUrl url( mApiRoot + QStringLiteral( "/v1/project/push/finish/%1" ).arg( transactionUUID ) );
  request.setUrl( url );
  request.setRawHeader( "Content-Type", "application/json" );
  request.setAttribute( static_cast<QNetworkRequest::Attribute>( AttrProjectFullName ), projectFullName );

  Q_ASSERT( !transaction.replyPushFinish );
  transaction.replyPushFinish = mManager->post( request, QByteArray() );
  connect( transaction.replyPushFinish, &QNetworkReply::finished, this, &MerginApi::pushFinishReplyFinished );

  CoreUtils::log( "push " + projectFullName, QStringLiteral( "Requesting transaction finish: " ) + transactionUUID );
}

void MerginApi::pushV2Finish( const QString &projectFullName )
{
  if ( !validateAuth() || mApiVersionStatus != MerginApiStatus::OK )
  {
    return;
  }

  Q_ASSERT( mTransactionalStatus.contains( projectFullName ) );
  TransactionStatus &transaction = mTransactionalStatus[projectFullName];

  // let's make sure all chunks are uploaded and have valid IDs
  for ( const MerginFile file : transaction.pushChanges.added )
  {
    if ( file.chunks.contains( sTempChunkId ) )
    {
      // some chunks were not uploaded!
      CoreUtils::log( "push " + projectFullName, QStringLiteral( "PROBLEM! Some chunks from added files list did not make it to server before push finish!" ) );
      finishTransaction( projectFullName, false );
      return;
    }
  }

  for ( const MerginFile file : transaction.pushChanges.updated )
  {
    if ( file.chunks.contains( sTempChunkId ) )
    {
      // some chunks were not uploaded!
      CoreUtils::log( "push " + projectFullName, QStringLiteral( "PROBLEM! Some chunks from updated files list did not make it to server before push finish!" ) );
      finishTransaction( projectFullName, false );
      return;
    }
  }

  QJsonArray added = prepareUploadChangesJSON( transaction.pushChanges.added );
  QJsonArray modified = prepareUploadChangesJSON( transaction.pushChanges.updated );
  QJsonArray removed = prepareUploadChangesJSON( transaction.pushChanges.removed );

  QJsonObject changes;
  changes.insert( "added", added );
  changes.insert( "updated", modified );
  changes.insert( "removed", removed );

  QJsonObject json;
  json.insert( QStringLiteral( "changes" ), changes );
  json.insert( QStringLiteral( "version" ), QString( "v%1" ).arg( transaction.version ) );

  QJsonDocument jsonDoc;
  jsonDoc.setObject( json );

  QNetworkRequest request = getDefaultRequest();

  QUrl url( mApiRoot + QStringLiteral( "/v2/projects/%1/versions" ).arg( transaction.projectId ) );
  request.setUrl( url );

  request.setRawHeader( "Content-Type", "application/json" );
  request.setAttribute( static_cast<QNetworkRequest::Attribute>( AttrProjectFullName ), projectFullName );

  Q_ASSERT( !transaction.replyPushFinish );
  transaction.replyPushFinish = mManager->post( request, jsonDoc.toJson( QJsonDocument::Compact ) );

  connect( transaction.replyPushFinish, &QNetworkReply::finished, this, &MerginApi::pushFinishReplyFinished );

  CoreUtils::log( "push " + projectFullName, QStringLiteral( "Requesting to create a new project version: %1" ).arg( transaction.version ) );
}

bool MerginApi::pullProject( const QString &projectNamespace, const QString &projectName, bool withAuth, bool ignoreSelectiveSync )
{
  QString projectFullName = getFullProjectName( projectNamespace, projectName );
  bool pullHasStarted = false;

  CoreUtils::log( "pull " + projectFullName, "### Starting ###" );

  QNetworkReply *reply = getProjectInfo( projectFullName, withAuth );
  if ( reply )
  {
    CoreUtils::log( "pull " + projectFullName, QStringLiteral( "Requesting project info: " ) + reply->request().url().toString() );

    Q_ASSERT( !mTransactionalStatus.contains( projectFullName ) );
    TransactionStatus transaction;

    transaction.replyPullProjectInfo = reply;
    transaction.type = TransactionStatus::Pull;

    LocalProject projectInfo = mLocalProjects.projectFromMerginName( projectFullName );
    if ( !projectInfo.isValid() )
    {
      // first-time download
      transaction.firstTimeDownload = true;
      transaction.ignoreSelectiveSync = ignoreSelectiveSync;
    }
    else
    {
      // regular pull, check if we ignore selective sync from the file flag
      bool selectiveSyncIgnored = QFileInfo::exists( projectInfo.projectDir + "/" + sIgnoreSelectiveSyncFileFlag );
      if ( selectiveSyncIgnored )
      {
        transaction.ignoreSelectiveSync = true;
      }
    }

    if ( transaction.ignoreSelectiveSync )
    {
      CoreUtils::log( "pull " + projectFullName, "Ignoring selective sync (mergin-config.json)!" );
    }

    mTransactionalStatus.insert( projectFullName, transaction );

    emit syncProjectStatusChanged( projectFullName, 0 );

    connect( reply, &QNetworkReply::finished, this, &MerginApi::pullInfoReplyFinished );
    pullHasStarted = true;
  }
  else
  {
    CoreUtils::log( "pull " + projectFullName, QStringLiteral( "FAILED to create project info request!" ) );
  }

  return pullHasStarted;
}

void MerginApi::authorize( const QString &login, const QString &password )
{
  if ( login.isEmpty() || password.isEmpty() )
  {
    emit authFailed();
    emit notifyError( QStringLiteral( "Please enter your login details" ) );
    return;
  }

  mUserAuth->blockSignals( true );
  mUserAuth->setPassword( password );
  mUserAuth->blockSignals( false );

  QNetworkRequest request = getDefaultRequest( false );
  QString urlString = mApiRoot + QStringLiteral( "/v1/auth/login" );
  QUrl url( urlString );
  request.setUrl( url );
  request.setRawHeader( "Content-Type", "application/json" );

  QJsonDocument jsonDoc;
  QJsonObject jsonObject;
  jsonObject.insert( QStringLiteral( "login" ), login );
  jsonObject.insert( QStringLiteral( "password" ), mUserAuth->password() );
  jsonDoc.setObject( jsonObject );
  QByteArray json = jsonDoc.toJson( QJsonDocument::Compact );

  QNetworkReply *reply = mManager->post( request, json );
  connect( reply, &QNetworkReply::finished, this, &MerginApi::authorizeFinished );
  CoreUtils::log( "auth", QStringLiteral( "Requesting authorization: " ) + url.toString() );
}

void MerginApi::requestSsoConfig()
{
  if ( !mApiSupportsSso )
  {
    CoreUtils::log( QStringLiteral( "SSO Auth" ), QStringLiteral( "User offline or requested sso auth for server that does not support sso!" ) );
    return;
  }

  QNetworkRequest request = getDefaultRequest( false );
  const QUrl url( mApiRoot + QStringLiteral( "/v2/sso/config" ) );
  request.setUrl( url );

  const QNetworkReply *reply = mManager->get( request );
  connect( reply, &QNetworkReply::finished, this, &MerginApi::ssoConfigReplyFinished );
  CoreUtils::log( "SSO", QStringLiteral( "Requesting sso configuration: " ) + url.toString() );
}

void MerginApi::ssoConfigReplyFinished()
{
  QNetworkReply *r = qobject_cast<QNetworkReply *>( sender() );
  Q_ASSERT( r );

  if ( r->error() == QNetworkReply::NoError )
  {

    const QJsonDocument doc = QJsonDocument::fromJson( r->readAll() );
    if ( doc.isObject() )
    {
      const QString clientId = doc.object().value( QStringLiteral( "client_id" ) ).toString();
      const QString flowType = doc.object().value( QStringLiteral( "tenant_flow_type" ) ).toString();

      if ( flowType == QLatin1String( "multi" ) )
      {
        // Multi tenant server, ask for email
        CoreUtils::log( "SSO", QStringLiteral( "Configuration retrieved, server is multi tenant" ) );
        emit ssoConfigIsMultiTenant();
      }
      else if ( !clientId.isEmpty() )
      {
        // Single tenant, proceed with oauth2 flow
        CoreUtils::log( "SSO", QStringLiteral( "Configuration retrieved, server is single tenant" ) );
        startSsoFlow( clientId );
      }
      else
      {
        CoreUtils::log( "SSO", QStringLiteral( "Server is single tenant but did not return a clientId, not good!" ) );
        emit notifyError( tr( "There is a problem with the server's SSO configuration. Contact the administrator." ) );
      }
    }
  }
  else
  {
    const QString serverMsg = extractServerErrorMsg( r->readAll() );
    CoreUtils::log( "SSO", QStringLiteral( "FAILED - %1. %2" ).arg( r->errorString(), serverMsg ) );
    emit notifyError( tr( "Error getting the SSO configuration from the server" ) );
  }

  r->deleteLater();
}

void MerginApi::requestSsoConnections( const QString &email )
{
  if ( !mApiSupportsSso )
  {
    CoreUtils::log( QStringLiteral( "SSO Auth" ), QStringLiteral( "User offline or requested sso auth for server that does not support sso!" ) );
    return;
  }

  QNetworkRequest request = getDefaultRequest( false );
  QUrl url( mApiRoot + QStringLiteral( "/v2/sso/connections" ) );
  QUrlQuery query;
  query.addQueryItem( QStringLiteral( "email" ), email.toUtf8().toPercentEncoding() );
  url.setQuery( query );
  request.setUrl( url );

  const QNetworkReply *reply = mManager->get( request );
  connect( reply, &QNetworkReply::finished, this, &MerginApi::ssoConnectionsReplyFinished );
  CoreUtils::log( "SSO", QStringLiteral( "Requesting available connections: " ) + url.toString() );
}

void MerginApi::ssoConnectionsReplyFinished()
{
  QNetworkReply *r = qobject_cast<QNetworkReply *>( sender() );
  Q_ASSERT( r );

  if ( r->error() == QNetworkReply::NoError )
  {

    const QJsonDocument doc = QJsonDocument::fromJson( r->readAll() );
    if ( doc.isObject() )
    {
      const QString clientId = doc.object().value( QStringLiteral( "id" ) ).toString();

      if ( clientId.isEmpty() )
      {
        // no connection found for requested domain
        // should not happen, as the server would return 404 in that case
        CoreUtils::log( "SSO", QStringLiteral( "No Connections available for the specified domain" ) );
        emit notifyError( tr( "SSO is not supported for the specified domain" ) );
      }
      else
      {
        startSsoFlow( clientId );
      }
    }
  }
  else
  {
    const QString serverMsg = extractServerErrorMsg( r->readAll() );
    CoreUtils::log( "SSO", QStringLiteral( "FAILED - %1. %2" ).arg( r->errorString(), serverMsg ) );
    const int statusCode = r->attribute( QNetworkRequest::HttpStatusCodeAttribute ).toInt();
    if ( statusCode == 404 )
      emit notifyError( tr( "SSO is not supported for the specified domain" ) );
    else
      emit notifyError( tr( "Error getting the SSO configuration from the server" ) );
  }

  r->deleteLater();
}

void MerginApi::registerUser( const QString &email,
                              const QString &password,
                              bool acceptedTOC )
{
  // Some very basic checks, so we do not validate everything
  if ( !CoreUtils::isValidEmail( email ) )
  {
    const QString msg = tr( "Please enter a valid email" );
    emit registrationFailed( msg, RegistrationError::RegistrationErrorType::EMAIL );
    return;
  }

  if ( password.isEmpty() || password.length() < 8 )
  {
    const QString msg = tr( "%1%3 Password must be at least 8 characters long and include:"
                            "<ul type=\"disc\">"
                            "%3 Lowercase characters (a-z)%4"
                            "%3 Uppercase characters (A-Z)%4"
                            "%3 At least one digit (0–9) or special character%4"
                            "%2%4%2" )
                        .arg( "<ul>", "</ul>", "<li>", "</li>" );
    emit registrationFailed( msg, RegistrationError::RegistrationErrorType::PASSWORD );
    return;

  }

  if ( !acceptedTOC )
  {
    QString msg = tr( "Please accept Terms and Privacy Policy" );
    emit registrationFailed( msg, RegistrationError::RegistrationErrorType::TOC );
    return;
  }

  // request
  QNetworkRequest request = getDefaultRequest( false );
  QString urlString = mApiRoot + QStringLiteral( "/v1/auth/register" );
  QUrl url( urlString );
  request.setUrl( url );
  request.setRawHeader( "Content-Type", "application/json" );

  QJsonDocument jsonDoc;
  QJsonObject jsonObject;
  jsonObject.insert( QStringLiteral( "email" ), email );
  jsonObject.insert( QStringLiteral( "password" ), password );
  jsonObject.insert( QStringLiteral( "api_key" ), getApiKey( mApiRoot ) );
  jsonDoc.setObject( jsonObject );
  QByteArray json = jsonDoc.toJson( QJsonDocument::Compact );
  QNetworkReply *reply = mManager->post( request, json );
  connect( reply, &QNetworkReply::finished, this, [ = ]()
  {
    this->registrationFinished( email, password );
  } );
  CoreUtils::log( "auth", QStringLiteral( "Requesting registration: " ) + url.toString() );
}

void MerginApi::postRegisterUser( const QString &marketingChannel, const QString &industry, bool wantsNewsletter )
{
  // Some very basic checks, so we do not validate everything
  if ( marketingChannel.isEmpty() || industry.isEmpty() )
  {
    const QString msg = tr( "Marketing source cannot be empty" );
    emit postRegistrationFailed( msg );
    return;
  }

  // Some very basic checks, so we do not validate everything
  if ( industry.isEmpty() )
  {
    const QString msg = tr( "Industry cannot be empty" );
    emit postRegistrationFailed( msg );
    return;
  }
  // request
  QNetworkRequest request = getDefaultRequest();
  const QString urlString = mApiRoot + QStringLiteral( "/v1/post-register" );
  const QUrl url( urlString );
  request.setUrl( url );
  request.setRawHeader( "Content-Type", "application/json" );

  QJsonDocument jsonDoc;
  QJsonObject jsonObject;
  jsonObject.insert( QStringLiteral( "industry" ), industry );
  jsonObject.insert( QStringLiteral( "marketing_channel" ), marketingChannel );
  jsonObject.insert( QStringLiteral( "subscribe" ), wantsNewsletter );
  jsonDoc.setObject( jsonObject );
  const QByteArray json = jsonDoc.toJson( QJsonDocument::Compact );
  const QNetworkReply *reply = mManager->post( request, json );
  connect( reply, &QNetworkReply::finished, this, &MerginApi::postRegistrationFinished );
  CoreUtils::log( "auth", QStringLiteral( "Requesting post-registration: " ) + url.toString() );
}

void MerginApi::getUserInfo()
{
  if ( !validateAuth() || mApiVersionStatus != MerginApiStatus::OK )
  {
    return;
  }

  QString urlString;
  if ( mServerType == MerginServerType::OLD )
  {
    if ( mUserAuth->authMethod() == MerginUserAuth::SSO )
    {
      CoreUtils::log( QStringLiteral( "Server API" ), QStringLiteral( "SSO user info is not available on old servers" ) );
      return;
    }
    urlString = mApiRoot + QStringLiteral( "/v1/user/%1" ).arg( mUserAuth->login() );
  }
  else
  {
    urlString = mApiRoot + QStringLiteral( "/v1/user/profile" );
  }

  QNetworkRequest request = getDefaultRequest( true );
  QUrl url( urlString );
  request.setUrl( url );

  QNetworkReply *reply = mManager->get( request );
  CoreUtils::log( "user info", QStringLiteral( "Requesting user info: " ) + url.toString() );
  connect( reply, &QNetworkReply::finished, this, &MerginApi::getUserInfoFinished );
}

void MerginApi::getWorkspaceInfo()
{
  if ( mServerType == MerginServerType::OLD )
  {
    return;
  }

  if ( mUserInfo->activeWorkspaceId() == -1 )
  {
    return;
  }

  if ( !validateAuth() || mApiVersionStatus != MerginApiStatus::OK )
  {
    return;
  }

  QString urlString = mApiRoot + QStringLiteral( "/v1/workspace/%1" ).arg( mUserInfo->activeWorkspaceId() );
  QNetworkRequest request = getDefaultRequest();
  QUrl url( urlString );
  request.setUrl( url );

  QNetworkReply *reply = mManager->get( request );
  CoreUtils::log( "workspace info", QStringLiteral( "Requesting workspace info: " ) + url.toString() );
  connect( reply, &QNetworkReply::finished, this, &MerginApi::getWorkspaceInfoReplyFinished );
}

void MerginApi::getServiceInfo()
{
  if ( !validateAuth() || mApiVersionStatus != MerginApiStatus::OK )
  {
    return;
  }

  QString urlString;

  if ( mServerType == MerginServerType::SAAS )
  {
    if ( mUserInfo->activeWorkspaceId() < 0 )
    {
      CoreUtils::log( QStringLiteral( "Service Info" ), QStringLiteral( "Skipped calling GET service info, no active workspace detected" ) );
      return;
    }

    urlString = mApiRoot + QStringLiteral( "/v1/workspace/%1/service" ).arg( mUserInfo->activeWorkspaceId() );
  }
  else if ( mServerType == MerginServerType::OLD )
  {
    urlString = mApiRoot + QStringLiteral( "/v1/user/service" );
  }
  else
  {
    return;
  }

  QNetworkRequest request = getDefaultRequest( true );
  QUrl url( urlString );
  request.setUrl( url );

  QNetworkReply *reply = mManager->get( request );

  connect( reply, &QNetworkReply::finished, this, &MerginApi::getServiceInfoReplyFinished );

  CoreUtils::log( "Service info", QStringLiteral( "Requesting service info: " ) + url.toString() );
}

void MerginApi::getServiceInfoReplyFinished()
{
  QNetworkReply *r = qobject_cast<QNetworkReply *>( sender() );
  Q_ASSERT( r );

  if ( r->error() == QNetworkReply::NoError )
  {
    CoreUtils::log( "Service info", QStringLiteral( "Success" ) );

    QJsonDocument doc = QJsonDocument::fromJson( r->readAll() );
    if ( doc.isObject() )
    {
      QJsonObject docObj = doc.object();
      mSubscriptionInfo->setFromJson( docObj );
    }
  }
  else
  {
    QString serverMsg = extractServerErrorMsg( r->readAll() );
    QString message = QStringLiteral( "Network API error: %1(): %2. %3" ).arg( QStringLiteral( "getServiceInfo" ), r->errorString(), serverMsg );
    CoreUtils::log( "Service info", QStringLiteral( "FAILED - %1" ).arg( message ) );

    mSubscriptionInfo->clear();

    int httpCode = r->attribute( QNetworkRequest::HttpStatusCodeAttribute ).toInt();
    if ( httpCode == 404 )
    {
      // no such API on the server, do not emit anything
    }
    else if ( httpCode == 403 )
    {
      // forbidden - I do not have enough rights to see this, do not emit anything
    }
    else
    {
      emit networkErrorOccurred( serverMsg, QStringLiteral( "Mergin API error: getServiceInfo" ) );
    }
  }

  r->deleteLater();
}

void MerginApi::clearAuth()
{
  mUserAuth->blockSignals( true );
  mUserInfo->blockSignals( true );
  mWorkspaceInfo->blockSignals( true );
  mSubscriptionInfo->blockSignals( true );

  mUserAuth->clear();
  mUserInfo->clear();
  mWorkspaceInfo->clear();
  mSubscriptionInfo->clear();

  mUserAuth->blockSignals( false );
  mUserInfo->blockSignals( false );
  mWorkspaceInfo->blockSignals( false );
  mSubscriptionInfo->blockSignals( false );

  emit subscriptionInfoChanged();
  emit workspaceInfoChanged();
  emit mUserInfo->activeWorkspaceChanged();
  emit mUserInfo->hasWorkspacesChanged();
  emit mUserInfo->userInfoChanged();
  emit authChanged();

  CoreUtils::log( QStringLiteral( "Auth" ), QStringLiteral( "Cleared auth and user data cache" ) );
}

QString MerginApi::resetPasswordUrl()
{
  if ( !mApiRoot.isEmpty() )
  {
    QUrl base( mApiRoot );
    return base.resolved( QUrl( "login/reset" ) ).toString();
  }
  return QString();
}

bool MerginApi::createProject( const QString &projectNamespace, const QString &projectName, bool isPublic )
{
  if ( !validateAuth() )
  {
    emit missingAuthorizationError( projectName );
    return false;
  }

  if ( mApiVersionStatus != MerginApiStatus::OK )
  {
    return false;
  }

  QString projectFullName = getFullProjectName( projectNamespace, projectName );

  QNetworkRequest request = getDefaultRequest();
  QUrl url( mApiRoot + QString( "/v1/project/%1" ).arg( projectNamespace ) );
  request.setUrl( url );
  request.setRawHeader( "Content-Type", "application/json" );
  request.setRawHeader( "Accept", "application/json" );
  request.setAttribute( static_cast<QNetworkRequest::Attribute>( AttrProjectFullName ), projectFullName );

  QJsonDocument jsonDoc;
  QJsonObject jsonObject;
  jsonObject.insert( QStringLiteral( "name" ), projectName );
  jsonObject.insert( QStringLiteral( "public" ), isPublic );
  jsonDoc.setObject( jsonObject );
  QByteArray json = jsonDoc.toJson( QJsonDocument::Compact );

  QNetworkReply *reply = mManager->post( request, json );
  connect( reply, &QNetworkReply::finished, this, &MerginApi::createProjectFinished );
  CoreUtils::log( "create " + projectFullName, QStringLiteral( "Requesting project creation: " ) + url.toString() );

  return true;
}

void MerginApi::deleteProject( const QString &projectNamespace, const QString &projectName, bool informUser )
{
  if ( !validateAuth() || mApiVersionStatus != MerginApiStatus::OK )
  {
    return;
  }

  QString projectFullName = getFullProjectName( projectNamespace, projectName );

  QNetworkRequest request = getDefaultRequest();
  QUrl url( mApiRoot + QStringLiteral( "/v1/project/%1" ).arg( projectFullName ) );
  request.setUrl( url );
  request.setAttribute( static_cast<QNetworkRequest::Attribute>( AttrProjectFullName ), projectFullName );
  QNetworkReply *reply = mManager->deleteResource( request );
  connect( reply, &QNetworkReply::finished, this, [this, informUser]()
  {
    this->deleteProjectFinished( informUser );
  } );
  CoreUtils::log( "delete " + projectFullName, QStringLiteral( "Requesting project deletion: " ) + url.toString() );
}

void MerginApi::saveAuthData()
{
  QSettings settings;
  settings.beginGroup( "Input/" );
  settings.setValue( "apiRoot", mApiRoot );
  settings.endGroup();

  mUserAuth->saveData();
}

void MerginApi::createProjectFinished()
{
  QNetworkReply *r = qobject_cast<QNetworkReply *>( sender() );
  Q_ASSERT( r );

  QString projectFullName = r->request().attribute( static_cast<QNetworkRequest::Attribute>( AttrProjectFullName ) ).toString();

  QString projectNamespace, projectName;
  extractProjectName( projectFullName, projectNamespace, projectName );

  if ( r->error() == QNetworkReply::NoError )
  {
    CoreUtils::log( "create " + projectFullName, QStringLiteral( "Success" ) );
    emit projectCreated( projectFullName, true );


    // Upload data if createProject has been called for a local project with empty namespace (case of migrating a project)
    for ( const LocalProject &info : mLocalProjects.projects() )
    {
      if ( info.projectName == projectName && info.projectNamespace.isEmpty() )
      {
        mLocalProjects.updateNamespace( info.projectDir, projectNamespace );
        emit projectAttachedToMergin( projectFullName, projectName );

        QDir projectDir( info.projectDir );
        if ( projectDir.exists() && !projectDir.isEmpty() )
        {
          CoreUtils::log( "create " + projectFullName, QStringLiteral( "Continuing with push" ) );
          pushProject( projectNamespace, projectName, true );
        }
      }
    }
  }
  else
  {
    const QByteArray data = r->readAll();
    const QString code = extractServerErrorCode( data );
    const QString serverMsg = extractServerErrorMsg( data );
    const QString message = QStringLiteral( "FAILED - %1: %2" ).arg( r->errorString(), serverMsg );
    const int httpCode = r->attribute( QNetworkRequest::HttpStatusCodeAttribute ).toInt();
    const SynchronizationError::ErrorType error = SynchronizationError::errorType( httpCode, serverMsg, code );

    CoreUtils::log( "create " + projectFullName, message );

    emit projectCreated( projectFullName, false );

    switch ( error )
    {
      case SynchronizationError::ErrorType::ProjectLimitHit:
      {
        int maxProjects = 0;
        const QVariant maxProjectVariant = extractServerErrorValue( data, "projects_quota" );
        if ( maxProjectVariant.isValid() )
        {
          maxProjects = maxProjectVariant.toInt();
        }
        emit projectLimitReached( maxProjects, serverMsg );
        break;
      }
      case SynchronizationError::ErrorType::NoPermissions:
      {
        emit notifyError( tr( "You don't have permission to create new projects in this workspace." ) );
        emit projectCreationFailed();
        break;
      }
      default:
      {
        emit notifyError( tr( "Couldn't create the project. Please try again later or contact support if the problem persists." ) );
        emit projectCreationFailed();
        emit networkErrorOccurred( serverMsg, QStringLiteral( "Mergin API error: createProject" ), httpCode, projectName, code );
      }
    }
  }
  r->deleteLater();
}

void MerginApi::deleteProjectFinished( bool informUser )
{
  QNetworkReply *r = qobject_cast<QNetworkReply *>( sender() );
  Q_ASSERT( r );

  QString projectFullName = r->request().attribute( static_cast<QNetworkRequest::Attribute>( AttrProjectFullName ) ).toString();

  if ( r->error() == QNetworkReply::NoError )
  {
    CoreUtils::log( "delete " + projectFullName, QStringLiteral( "Success" ) );

    if ( informUser )
      emit notifySuccess( QStringLiteral( "Project deleted" ) );

    emit serverProjectDeleted( projectFullName, true );
  }
  else
  {
    QString serverMsg = extractServerErrorMsg( r->readAll() );
    CoreUtils::log( "delete " + projectFullName, QStringLiteral( "FAILED - %1. %2" ).arg( r->errorString(), serverMsg ) );
    emit serverProjectDeleted( projectFullName, false );
    emit networkErrorOccurred( serverMsg, QStringLiteral( "Mergin API error: deleteProject" ) );
  }
  r->deleteLater();
}

void MerginApi::authorizeFinished()
{
  QNetworkReply *r = qobject_cast<QNetworkReply *>( sender() );
  Q_ASSERT( r );

  if ( r->error() == QNetworkReply::NoError )
  {
    CoreUtils::log( "auth", QStringLiteral( "Success" ) );
    const QByteArray data = r->readAll();
    QJsonDocument doc = QJsonDocument::fromJson( data );
    if ( doc.isObject() )
    {
      QJsonObject docObj = doc.object();
      mUserAuth->setFromJson( docObj );
    }
    else
    {
      // keep login and password, but clear token
      // this is problem with internet connection or server
      // so do not force user to input login credentials again
      mUserAuth->clearTokenData();
      emit authFailed();
      CoreUtils::log( "Auth", QStringLiteral( "FAILED - invalid JSON response" ) );
      emit notifyError( "Internal server error during authorization" );
    }
  }
  else
  {
    QString serverMsg = extractServerErrorMsg( r->readAll() );
    QVariant statusCode = r->attribute( QNetworkRequest::HttpStatusCodeAttribute );
    int status = statusCode.toInt();
    CoreUtils::log( "Auth", QStringLiteral( "FAILED - %1. %2 (%3)" ).arg( r->errorString(), serverMsg, QString::number( status ) ) );

    if ( status == 401 )
    {
      // OK, we have INVALID login or password or
      // our user got blocked on the server by admin or owner
      // lets show error to user and let him try different credentials
      emit authFailed();
      emit notifyError( serverMsg );

      mUserAuth->blockSignals( true );
      mUserAuth->setLogin( QString() );
      mUserAuth->setPassword( QString() );
      mUserAuth->blockSignals( false );

    }
    else
    {
      // keep login and password
      // this is problem with internet connection or server
      // so do not force user to input login credentials again
      emit networkErrorOccurred( serverMsg, QStringLiteral( "Mergin API error: authorize" ) );
    }

    // in case of any error, just clean token and request new one
    mUserAuth->clearTokenData();
  }

  if ( mAuthLoopEvent.isRunning() )
  {
    mAuthLoopEvent.exit();
  }
  r->deleteLater();
}

void MerginApi::registrationFinished( const QString &login, const QString &password )
{
  QNetworkReply *r = qobject_cast<QNetworkReply *>( sender() );
  Q_ASSERT( r );

  if ( r->error() == QNetworkReply::NoError )
  {
    CoreUtils::log( "register", QStringLiteral( "Success" ) );
    QString msg = tr( "Registration successful" );
    emit notifySuccess( msg );

    if ( !login.isEmpty() && !password.isEmpty() ) // log in immediately
      authorize( login, password );

    emit registrationSucceeded();
  }
  else
  {
    const QByteArray data = r->readAll();
    const QString serverErrorCode = extractServerErrorCode( data );
    QString serverMsg = extractServerErrorMsg( data );
    CoreUtils::log( "register", QStringLiteral( "FAILED - %1. %2" ).arg( r->errorString(), serverMsg ) );
    const QVariant statusCode = r->attribute( QNetworkRequest::HttpStatusCodeAttribute );
    const int status = statusCode.toInt();
    if ( status == 401 || status == 400 )
    {
      if ( serverErrorCode == "InvalidUsername" || serverErrorCode == "InvalidEmail" )
      {
        const QString msg = tr( "Please enter a valid email" );
        emit registrationFailed( msg, RegistrationError::RegistrationErrorType::EMAIL );
        emit notifyError( tr( "Registration failed" ) );
      }
      else if ( serverErrorCode == "ExistingEmail" )
      {
        const QString msg = tr( "This email address is already registered" );
        emit registrationFailed( msg, RegistrationError::RegistrationErrorType::EMAIL );
        emit notifyError( tr( "Registration failed" ) );
      }
      else if ( serverErrorCode == "InvalidPassword" )
      {
        const QString msg = tr( "%1%3 Password must be at least 8 characters long and include:"
                                "<ul type=\"disc\">"
                                "%3 Lowercase characters (a-z)%4"
                                "%3 Uppercase characters (A-Z)%4"
                                "%3 At least one digit (0–9) or special character%4"
                                "%2%4%2" )
                            .arg( "<ul>", "</ul>", "<li>", "</li>" );
        emit registrationFailed( msg, RegistrationError::RegistrationErrorType::PASSWORD );
        emit notifyError( tr( "Registration failed" ) );
      }
      else
      {
        emit registrationFailed( serverMsg, RegistrationError::RegistrationErrorType::OTHER );
        emit notifyError( serverMsg );
      }
    }
    else if ( status == 404 )
    {
      // the self-registration is not allowed on the server
      const QString msg = tr( "New registrations are not allowed on the selected server. Please check with your administrator." );
      emit registrationFailed( msg, RegistrationError::RegistrationErrorType::OTHER );
      emit notifyError( msg );
    }
    else
    {
      const QString msg = QStringLiteral( "Mergin API error: register" );
      emit registrationFailed( msg, RegistrationError::RegistrationErrorType::OTHER );
      emit networkErrorOccurred( serverMsg, msg );
    }
  }
  r->deleteLater();
}

void MerginApi::postRegistrationFinished()
{
  QNetworkReply *r = qobject_cast<QNetworkReply *>( sender() );
  Q_ASSERT( r );

  if ( r->error() == QNetworkReply::NoError )
  {
    CoreUtils::log( "post-register", QStringLiteral( "Success" ) );
    emit postRegistrationSucceeded();
  }
  else
  {
    QString serverMsg = extractServerErrorMsg( r->readAll() );
    CoreUtils::log( "post-register", QStringLiteral( "FAILED - %1. %2" ).arg( r->errorString(), serverMsg ) );
    QVariant statusCode = r->attribute( QNetworkRequest::HttpStatusCodeAttribute );
    int status = statusCode.toInt();
    emit postRegistrationFailed( QStringLiteral( "Post-registation failed %1" ).arg( serverMsg ) );
  }
  emit notifySuccess( tr( "Workspace created" ) );
  r->deleteLater();
}

void MerginApi::pingMerginReplyFinished()
{
  QNetworkReply *r = qobject_cast<QNetworkReply *>( sender() );
  Q_ASSERT( r );
  QString apiVersion;
  QString serverMsg;
  bool serverSupportsSubscriptions = false;

  if ( r->error() == QNetworkReply::NoError )
  {
    CoreUtils::log( "ping", QStringLiteral( "Success" ) );
    QJsonDocument doc = QJsonDocument::fromJson( r->readAll() );
    if ( doc.isObject() )
    {
      QJsonObject obj = doc.object();
      apiVersion = obj.value( QStringLiteral( "version" ) ).toString();
      serverSupportsSubscriptions = obj.value( QStringLiteral( "subscriptions_enabled" ) ).toBool();
    }
  }
  else
  {
    serverMsg = extractServerErrorMsg( r->readAll() );
    CoreUtils::log( "ping", QStringLiteral( "FAILED - %1. %2" ).arg( r->errorString(), serverMsg ) );
  }
  r->deleteLater();
  emit pingMerginFinished( apiVersion, serverSupportsSubscriptions, serverMsg );
}

void MerginApi::onPlanProductIdChanged()
{
  if ( mUserAuth->hasAuthData() )
  {
    if ( mServerType == MerginServerType::OLD )
    {
      getUserInfo();
    }
    else
    {
      getWorkspaceInfo();
    }
  }
}

QNetworkReply *MerginApi::getProjectInfo( const QString &projectFullName, bool withAuth )
{
  if ( withAuth && !validateAuth() )
  {
    emit missingAuthorizationError( projectFullName );
    return nullptr;
  }

  if ( mApiVersionStatus != MerginApiStatus::OK )
  {
    return nullptr;
  }

  int sinceVersion = -1;
  LocalProject projectInfo = mLocalProjects.projectFromMerginName( projectFullName );
  if ( projectInfo.isValid() )
  {
    // let's also fetch the recent history of diffable files
    // (the "since" is inclusive, so if we are on v2, we want to use since=v3 which will include v2->v3, v3->v4, ...)
    sinceVersion = projectInfo.localVersion + 1;
  }

  QUrlQuery query;
  if ( sinceVersion != -1 )
    query.addQueryItem( QStringLiteral( "since" ), QStringLiteral( "v%1" ).arg( sinceVersion ) );

  QUrl url( mApiRoot + QStringLiteral( "/v1/project/%1" ).arg( projectFullName ) );
  url.setQuery( query );

  QNetworkRequest request = getDefaultRequest( withAuth );
  request.setUrl( url );
  request.setAttribute( static_cast<QNetworkRequest::Attribute>( AttrProjectFullName ), projectFullName );

  return mManager->get( request );
}

bool MerginApi::validateAuth()
{
  if ( !mUserAuth->hasAuthData() )
  {
    emit authRequested();
    return false;
  }

  if ( !mUserAuth->hasValidToken() )
  {
    CoreUtils::log( QStringLiteral( "MerginApi" ), QStringLiteral( "Requesting authorization because of missing or expired token." ) );

    switch ( mUserAuth->authMethod() )
    {
      case MerginUserAuth::AuthMethod::SSO:
        // we need to request auth again
        emit ssoLoginExpired();
        return false;
      case MerginUserAuth::AuthMethod::Password:
        refreshAuthToken();
        return true;
    }
  }

  return true;
}

void MerginApi::checkMerginVersion( QString apiVersion, bool serverSupportsSubscriptions, QString msg )
{
  setApiSupportsSubscriptions( serverSupportsSubscriptions );

  if ( msg.isEmpty() )
  {
    int major = -1;
    int minor = -1;

    bool validVersion = parseVersion( apiVersion, major, minor );

    if ( !validVersion )
    {
      setApiVersionStatus( MerginApiStatus::NOT_FOUND );
      return;
    }

    if ( ( MERGIN_API_VERSION_MAJOR == major && MERGIN_API_VERSION_MINOR <= minor ) || ( MERGIN_API_VERSION_MAJOR < major ) )
    {
      setApiVersionStatus( MerginApiStatus::OK );
    }
    else
    {
      setApiVersionStatus( MerginApiStatus::INCOMPATIBLE );
    }
  }
  else
  {
    setApiVersionStatus( MerginApiStatus::NOT_FOUND );
  }
}

bool MerginApi::extractProjectName( const QString &sourceString, QString &projectNamespace, QString &name )
{
  QStringList parts = sourceString.split( "/" );
  if ( parts.length() > 1 )
  {
    projectNamespace = parts.at( parts.length() - 2 );
    name = parts.last();
    return true;
  }
  else
  {
    name = sourceString;
    return false;
  }
}

QString MerginApi::extractServerErrorCode( const QByteArray &data )
{
  const QVariant code = extractServerErrorValue( data, QStringLiteral( "code" ) );
  if ( code.isValid() )
    return code.toString();
  return {};
}

QString MerginApi::extractServerErrorDescription( const QByteArray &data )
{
  const QVariant code = extractServerErrorValue( data, QStringLiteral( "error" ) );
  if ( code.isValid() )
    return code.toString();
  return {};
}

QVariant MerginApi::extractServerErrorValue( const QByteArray &data, const QString &key )
{
  const QJsonDocument doc = QJsonDocument::fromJson( data );
  if ( doc.isObject() )
  {
    const QJsonObject obj = doc.object();
    if ( obj.contains( key ) )
    {
      const QJsonValue val = obj.value( key );
      return val.toVariant();
    }
  }

  return {};
}

QString MerginApi::extractServerErrorMsg( const QByteArray &data )
{
  QString serverMsg = "[can't parse server error]";
  QJsonDocument doc = QJsonDocument::fromJson( data );
  if ( doc.isObject() )
  {
    QJsonObject obj = doc.object();
    if ( obj.contains( QStringLiteral( "detail" ) ) )
    {
      QJsonValue vDetail = obj.value( "detail" );
      if ( vDetail.isString() )
      {
        serverMsg = vDetail.toString();
      }
      else if ( vDetail.isObject() )
      {
        serverMsg = QJsonDocument( vDetail.toObject() ).toJson();
      }
    }
    else if ( obj.contains( QStringLiteral( "name" ) ) )
    {
      QJsonValue val = obj.value( "name" );
      if ( val.isArray() )
      {
        QJsonArray errors = val.toArray();
        QStringList messages;
        for ( auto it = errors.constBegin(); it != errors.constEnd(); ++it )
        {
          messages << it->toString();
        }
        serverMsg = messages.join( " " );
      }
    }
    else
    {
      serverMsg = "[can't parse server error]";
    }
  }
  else
  {
    // take only first 1000 bytes of the message ~ there are situations when data is an unclosed string that would eat the whole log memory
    serverMsg = data.mid( 0, 1000 );
  }

  return serverMsg;
}


LocalProject MerginApi::getLocalProject( const QString &projectFullName )
{
  return mLocalProjects.projectFromMerginName( projectFullName );
}

ProjectDiff MerginApi::localChanges( const QString &projectDir )
{
  MerginProjectMetadata projectMetadata = MerginProjectMetadata::fromCachedJson( projectDir + "/" + sMetadataFile );
  QList<MerginFile> localFiles = getLocalProjectFiles( projectDir + "/" );

  SelectiveSyncConfig config = SelectiveSyncConfig::fromFile( projectDir + "/" + sSelectiveSyncConfigFile );

  return compareProjectFiles( projectMetadata.files, projectMetadata.files, localFiles, projectDir, config.isValid, config );
}

bool MerginApi::parseVersion( const QString &version, int &major, int &minor )
{
  if ( version.isNull() || version.isEmpty() )
    return false;

  QStringList versionParts = version.split( '.' );

  if ( versionParts.size() != 3 )
    return false;

  bool majorOk, minorOk;
  major = versionParts[0].toInt( &majorOk );
  minor = versionParts[1].toInt( &minorOk );

  if ( !majorOk || !minorOk )
    return false;

  return true;
}

bool MerginApi::parseVersion( const QString &version, int &major, int &minor, int &patch )
{
  if ( version.isNull() || version.isEmpty() )
    return false;

  QStringList versionParts = version.split( '.' );

  if ( versionParts.size() != 3 )
    return false;

  bool majorOk, minorOk, patchOk;
  major = versionParts[0].toInt( &majorOk );
  minor = versionParts[1].toInt( &minorOk );
  patch = versionParts[2].toInt( &patchOk );

  if ( !majorOk || !minorOk || !patchOk )
    return false;

  return true;
}

bool MerginApi::hasLocalChanges( const QString &projectDir )
{
  if ( projectDir.isEmpty() || !QFileInfo::exists( projectDir ) )
  {
    return false; // invalid project dir
  }

  const QString metadataFilePath = projectDir + "/" + sMetadataFile;

  // If the project does not have metadata file, there are local changes
  if ( !QFileInfo::exists( metadataFilePath ) )
  {
    return true;
  }

  const MerginProjectMetadata projectMetadata = MerginProjectMetadata::fromCachedJson( metadataFilePath );
  const QList<MerginFile> localFiles = getLocalProjectFiles( projectDir + "/" );

  SelectiveSyncConfig config;
  bool selectiveSyncIgnored = QFileInfo::exists( projectDir + "/" + sIgnoreSelectiveSyncFileFlag );

  if ( !selectiveSyncIgnored )
  {
    config = SelectiveSyncConfig::fromFile( projectDir + "/" + sSelectiveSyncConfigFile );
  }

  return hasLocalChanges( projectMetadata.files, localFiles, projectDir, config );
}

QString MerginApi::getTempProjectDir( const QString &projectFullName )
{
  return mDataDir + "/" + TEMP_FOLDER + projectFullName;
}

QString MerginApi::getFullProjectName( QString projectNamespace, QString projectName ) // TODO: move to inpututils?
{
  return QString( "%1/%2" ).arg( projectNamespace ).arg( projectName );
}

MerginApiStatus::VersionStatus MerginApi::apiVersionStatus() const
{
  return mApiVersionStatus;
}

void MerginApi::setApiVersionStatus( const MerginApiStatus::VersionStatus &apiVersionStatus )
{
  if ( mApiVersionStatus != apiVersionStatus )
  {
    mApiVersionStatus = apiVersionStatus;
    emit apiVersionStatusChanged();
  }
}

void MerginApi::pingMergin()
{
  if ( mApiVersionStatus == MerginApiStatus::OK ) return;

  setApiVersionStatus( MerginApiStatus::PENDING );

  QNetworkRequest request = getDefaultRequest( false );
  QUrl url( mApiRoot + QStringLiteral( "/ping" ) );
  request.setUrl( url );

  QNetworkReply *reply = mManager->get( request );
  CoreUtils::log( "ping", QStringLiteral( "Requesting: " ) + url.toString() );
  connect( reply, &QNetworkReply::finished, this, &MerginApi::pingMerginReplyFinished );
}

void MerginApi::migrateProjectToMergin( const QString &projectName, const QString &projectNamespace )
{
  CoreUtils::log( "migrate project", projectName );
  if ( projectNamespace.isEmpty() )
  {
    createProject( mUserInfo->username(), projectName );
  }
  else
  {
    createProject( projectNamespace, projectName );
  }
}

void MerginApi::detachProjectFromMergin( const QString &projectNamespace, const QString &projectName, bool informUser )
{
  // Remove mergin folder
  QString projectFullName = getFullProjectName( projectNamespace, projectName );
  LocalProject projectInfo = mLocalProjects.projectFromMerginName( projectFullName );

  if ( projectInfo.isValid() )
  {
    CoreUtils::removeDir( projectInfo.projectDir + "/.mergin" );
  }

  // Update localProject
  mLocalProjects.updateNamespace( projectInfo.projectDir, "" );
  mLocalProjects.updateLocalVersion( projectInfo.projectDir, -1 );

  if ( informUser )
    emit notifySuccess( tr( "Project detached from the server" ) );

  emit projectDetached( projectFullName );
}

QString MerginApi::apiRoot() const
{
  return mApiRoot;
}

void MerginApi::setApiRoot( const QString &apiRoot )
{
  QString newApiRoot;
  if ( apiRoot.isEmpty() )
  {
    newApiRoot = defaultApiRoot();
  }
  else
  {
    newApiRoot = apiRoot;
  }

  // Api root should not include the trailing slash!
  while ( newApiRoot.endsWith( "/" ) )
  {
    newApiRoot.chop( 1 );
  }

  if ( newApiRoot != mApiRoot )
  {
    mApiRoot = newApiRoot;

    QSettings settings;
    settings.setValue( QStringLiteral( "Input/apiRoot" ), mApiRoot );

    emit apiRootChanged();
  }
}

QList<MerginFile> MerginApi::getLocalProjectFiles( const QString &projectPath )
{
  QElapsedTimer timer;
  timer.start();

  QList<MerginFile> merginFiles;
  ProjectChecksumCache checksumCache( projectPath );

  QSet<QString> localFiles = listFiles( projectPath );
  for ( QString p : localFiles )
  {
    MerginFile file;
    file.checksum = checksumCache.get( p );
    file.path = p;
    QFileInfo info( projectPath + p );
    file.size = info.size();
    merginFiles.append( file );
  }

  qint64 elapsed = timer.elapsed();
  if ( elapsed > 100 )
  {
    CoreUtils::log( "Local File", QStringLiteral( "It took %1 ms to create MerginFiles for %2 local files for %3." ).arg( elapsed ).arg( localFiles.count() ).arg( projectPath ) );
  }
  return merginFiles;
}

void MerginApi::listProjectsReplyFinished( QString requestId )
{
  QNetworkReply *r = qobject_cast<QNetworkReply *>( sender() );
  Q_ASSERT( r );

  int projectCount = -1;
  int requestedPage = 1;
  MerginProjectsList projectList;

  if ( r->error() == QNetworkReply::NoError )
  {
    QUrlQuery query( r->request().url().query() );
    requestedPage = query.queryItemValue( "page" ).toInt();

    QByteArray data = r->readAll();
    QJsonDocument doc = QJsonDocument::fromJson( data );

    if ( doc.isObject() )
    {
      projectCount = doc.object().value( "count" ).toInt();
      projectList = parseProjectsFromJson( doc );
    }

    CoreUtils::log( "list projects", QStringLiteral( "Success - got %1 projects" ).arg( projectList.count() ) );
  }
  else
  {
    QString serverMsg = extractServerErrorMsg( r->readAll() );
    QString message = QStringLiteral( "Network API error: %1(): %2. %3" ).arg( QStringLiteral( "listProjects" ), r->errorString(), serverMsg );
    emit networkErrorOccurred( serverMsg, QStringLiteral( "Mergin API error: listProjects" ) );
    CoreUtils::log( "list projects", QStringLiteral( "FAILED - %1" ).arg( message ) );

    emit listProjectsFailed();
  }

  r->deleteLater();

  emit listProjectsFinished( projectList, projectCount, requestedPage, requestId );
}

void MerginApi::listProjectsByNameReplyFinished( QString requestId )
{
  QNetworkReply *r = qobject_cast<QNetworkReply *>( sender() );
  Q_ASSERT( r );

  MerginProjectsList projectList;

  if ( r->error() == QNetworkReply::NoError )
  {
    QByteArray data = r->readAll();
    QJsonDocument json = QJsonDocument::fromJson( data );
    projectList = parseProjectsFromJson( json );
    CoreUtils::log( "list projects by name", QStringLiteral( "Success - got %1 projects" ).arg( projectList.count() ) );
  }
  else
  {
    QString serverMsg = extractServerErrorMsg( r->readAll() );
    QString message = QStringLiteral( "Network API error: %1(): %2. %3" ).arg( QStringLiteral( "listProjectsByName" ), r->errorString(), serverMsg );
    emit networkErrorOccurred( serverMsg, QStringLiteral( "Mergin API error: listProjectsByName" ) );
    CoreUtils::log( "list projects by name", QStringLiteral( "FAILED - %1" ).arg( message ) );

    emit listProjectsFailed();
  }

  r->deleteLater();

  emit listProjectsByNameFinished( projectList, requestId );
}


void MerginApi::finalizeProjectPullCopy( const QString &projectFullName, const QString &projectDir, const QString &tempDir, const QString &filePath, const QList<DownloadQueueItem> &items )
{
  CoreUtils::log( "pull " + projectFullName, QStringLiteral( "Copying new content of " ) + filePath );

  QString dest = projectDir + "/" + filePath;
  createPathIfNotExists( dest );

  QFile f( dest );
  if ( !f.open( QIODevice::WriteOnly ) )
  {
    CoreUtils::log( "pull " + projectFullName, "Failed to open file for writing " + dest );
    return;
  }

  // assemble file from tmp files
  for ( const auto &item : items )
  {
    QFile fTmp( tempDir + "/" + item.tempFileName );
    if ( !fTmp.open( QIODevice::ReadOnly ) )
    {
      CoreUtils::log( "pull " + projectFullName, "Failed to open temp file for reading " + item.tempFileName );
      return;
    }
    f.write( fTmp.readAll() );
  }

  f.close();

  // if diffable, copy to .mergin dir so we have a basefile
  if ( MerginApi::isFileDiffable( filePath ) )
  {
    QString basefile = projectDir + "/.mergin/" + filePath;
    createPathIfNotExists( basefile );

    if ( !QFile::remove( basefile ) )
    {
      CoreUtils::log( "pull " + projectFullName, "failed to remove old basefile for: " + filePath );
    }
    if ( !QFile::copy( dest, basefile ) )
    {
      CoreUtils::log( "pull " + projectFullName, "failed to copy new basefile for: " + filePath );
    }
  }
}


bool MerginApi::finalizeProjectPullApplyDiff( const QString &projectFullName, const QString &projectDir, const QString &tempDir, const QString &filePath, const QList<DownloadQueueItem> &items )
{
  CoreUtils::log( "pull " + projectFullName, QStringLiteral( "Applying diff to " ) + filePath );

  // update diffable files that have been modified on the server
  // - if they were not modified locally, the server changes will be simply applied
  // - if they were modified locally, local changes will be rebased on top of server changes

  QString src = tempDir + "/" + CoreUtils::uuidWithoutBraces( QUuid::createUuid() );
  QString dest = projectDir + "/" + filePath;
  QString basefile = projectDir + "/.mergin/" + filePath;

  LocalProject info = mLocalProjects.projectFromMerginName( projectFullName );

  // add conflict files to project dir so they can be synced
  QString conflictfile = CoreUtils::findUniquePath( CoreUtils::generateEditConflictFileName( dest, mUserInfo->username(), info.localVersion ) );

  createPathIfNotExists( src );
  createPathIfNotExists( dest );
  createPathIfNotExists( basefile ); // todo: how could this not exist?

  QStringList diffFiles;
  for ( const auto &item : items )
    diffFiles << tempDir + "/" + item.tempFileName;

  //
  // let's first assemble server's file from our basefile + diffs
  //

  if ( !QFile::copy( basefile, src ) )
  {
    CoreUtils::log( "pull " + projectFullName, "assemble server file fail: copying failed " + basefile + " to " + src );

    // TODO: this is a critical failure - we should abort pull
  }

  if ( !GeodiffUtils::applyDiffs( src, diffFiles ) )
  {
    CoreUtils::log( "pull " + projectFullName, "server file assembly failed: " + filePath );

    // TODO: this is a critical failure - we should abort pull
    // TODO: we could try to delete the basefile and re-download it from scratch on next sync
  }
  else
  {
    CoreUtils::log( "pull " + projectFullName, "server file assembly successful: " + filePath );
  }

  //
  // now we are ready for the update of our local file
  //
  bool hasConflicts = false;

  bool res = GeodiffUtils::rebase( basefile,
                                   src,
                                   dest,
                                   conflictfile
                                 );
  if ( res )
  {
    CoreUtils::log( "pull " + projectFullName, "geodiff rebase successful: " + filePath );
  }
  else
  {
    CoreUtils::log( "pull " + projectFullName, "geodiff rebase failed! " + filePath );

    // not good... something went wrong in rebase - we need to save the local changes
    // let's put them into a conflict file and use the server version
    hasConflicts = true;
    LocalProject info = mLocalProjects.projectFromMerginName( projectFullName );
    QString newDest = CoreUtils::findUniquePath( CoreUtils::generateConflictedCopyFileName( dest, mUserInfo->username(), info.localVersion ) );
    if ( !QFile::rename( dest, newDest ) )
    {
      CoreUtils::log( "pull " + projectFullName, "failed rename of conflicting file after failed geodiff rebase: " + filePath );
    }
    if ( !QFile::copy( src, dest ) )
    {
      CoreUtils::log( "pull " + projectFullName, "failed to update local conflicting file after failed geodiff rebase: " + filePath );
    }
  }

  //
  // finally update our basefile
  //

  if ( !QFile::remove( basefile ) )
  {
    CoreUtils::log( "pull " + projectFullName, "failed removal of old basefile: " + filePath );

    // TODO: this is a critical failure - we should abort pull
  }
  if ( !QFile::rename( src, basefile ) )
  {
    CoreUtils::log( "pull " + projectFullName, "failed rename of basefile using new server content: " + filePath );

    // TODO: this is a critical failure - we should abort pull
  }
  return hasConflicts;
}

void MerginApi::finalizeProjectPull( const QString &projectFullName )
{
  Q_ASSERT( mTransactionalStatus.contains( projectFullName ) );
  TransactionStatus &transaction = mTransactionalStatus[projectFullName];

  QString projectDir = transaction.projectDir;
  QString tempProjectDir = getTempProjectDir( projectFullName );

  CoreUtils::log( "pull " + projectFullName, "Running update tasks" );

  for ( const PullTask &finalizationItem : transaction.pullTasks )
  {
    switch ( finalizationItem.method )
    {
      case PullTask::Copy:
      {
        finalizeProjectPullCopy( projectFullName, projectDir, tempProjectDir, finalizationItem.filePath, finalizationItem.data );
        break;
      }

      case PullTask::CopyConflict:
      {
        // move local file to conflict file
        QString origPath = projectDir + "/" + finalizationItem.filePath;
        LocalProject info = mLocalProjects.projectFromMerginName( projectFullName );
        QString newPath = CoreUtils::findUniquePath( CoreUtils::generateConflictedCopyFileName( origPath, mUserInfo->username(), info.localVersion ) );
        if ( !QFile::rename( origPath, newPath ) )
        {
          CoreUtils::log( "pull " + projectFullName, "failed rename of conflicting file: " + finalizationItem.filePath );
        }
        else
        {
          CoreUtils::log( "pull " + projectFullName, "Local file renamed due to conflict with server: " + finalizationItem.filePath );
        }
        finalizeProjectPullCopy( projectFullName, projectDir, tempProjectDir, finalizationItem.filePath, finalizationItem.data );
        break;
      }

      case PullTask::ApplyDiff:
      {
        // applying diff can result in conflicted copy too, in this case
        // we need to update gpkgSchemaChanged flag.
        bool res = finalizeProjectPullApplyDiff( projectFullName, projectDir, tempProjectDir, finalizationItem.filePath, finalizationItem.data );
        transaction.gpkgSchemaChanged = res;
        break;
      }

      case PullTask::Delete:
      {
        CoreUtils::log( "pull " + projectFullName, "Removing local file: " + finalizationItem.filePath );
        QFile file( projectDir + "/" + finalizationItem.filePath );
        file.remove();
        break;
      }
    }

    // remove tmp files associated with this item
    for ( const auto &downloadItem : finalizationItem.data )
    {
      if ( !QFile::remove( tempProjectDir + "/" + downloadItem.tempFileName ) )
        CoreUtils::log( "pull " + projectFullName, "Failed to remove temporary file " + downloadItem.tempFileName );
    }
  }

  // check there are no files left
  int tmpFilesLeft = QDir( tempProjectDir ).entryList( QDir::NoDotAndDotDot ).count();
  if ( tmpFilesLeft )
  {
    CoreUtils::log( "pull " + projectFullName, "Some temporary files were left - this should not happen..." );
  }

  QDir( tempProjectDir ).removeRecursively();

  // add the local project if not there yet
  if ( !mLocalProjects.projectFromMerginName( projectFullName ).isValid() )
  {
    QString projectNamespace, projectName;
    extractProjectName( projectFullName, projectNamespace, projectName );

    // remove download in progress file
    if ( !QFile::remove( CoreUtils::downloadInProgressFilePath( transaction.projectDir ) ) )
      CoreUtils::log( QStringLiteral( "sync %1" ).arg( projectFullName ), QStringLiteral( "Failed to remove download in progress file for project name %1" ).arg( projectName ) );

    mLocalProjects.addMerginProject( projectDir, projectNamespace, projectName );
  }

  finishTransaction( projectFullName, true );
}


void MerginApi::pushStartReplyFinished()
{
  QNetworkReply *r = qobject_cast<QNetworkReply *>( sender() );
  Q_ASSERT( r );

  QString projectFullName = r->request().attribute( static_cast<QNetworkRequest::Attribute>( AttrProjectFullName ) ).toString();

  Q_ASSERT( mTransactionalStatus.contains( projectFullName ) );
  TransactionStatus &transaction = mTransactionalStatus[projectFullName];
  Q_ASSERT( r == transaction.replyPushStart );

  if ( r->error() == QNetworkReply::NoError )
  {
    QByteArray data = r->readAll();

    transaction.replyPushStart->deleteLater();
    transaction.replyPushStart = nullptr;

    QList<MerginFile> files = transaction.pushQueue;
    if ( !files.isEmpty() )
    {
      QString transactionUUID;
      QJsonDocument doc = QJsonDocument::fromJson( data );
      if ( doc.isObject() )
      {
        QJsonObject docObj = doc.object();
        transactionUUID = docObj.value( QStringLiteral( "transaction" ) ).toString();
        transaction.transactionUUID = transactionUUID;
      }

      if ( transaction.transactionUUID.isEmpty() )
      {
        CoreUtils::log( "push " + projectFullName, QStringLiteral( "Fail! Could not acquire transaction ID" ) );
        finishTransaction( projectFullName, false );
      }

      CoreUtils::log( "push " + projectFullName, QStringLiteral( "Push request accepted. Transaction ID: " ) + transactionUUID );

      MerginFile file = files.first();
      pushFile( projectFullName, file );
      emit pushFilesStarted();
    }
    else  // pushing only files to be removed
    {
      // we are done here - no upload of chunks, no request to "finish"
      // because server immediatelly creates a new version without starting a transaction to upload chunks

      CoreUtils::log( "push " + projectFullName, QStringLiteral( "Push request accepted and no files to upload" ) );

      transaction.projectMetadata = data;
      transaction.version = MerginProjectMetadata::fromJson( data ).version;

      finishTransaction( projectFullName, true );
    }
  }
  else
  {
    QString serverMsg;
    QString serverErrorCode;
    SynchronizationError::ErrorType error = SynchronizationError::ErrorType::NoError;
    const int httpCode = r->attribute( QNetworkRequest::HttpStatusCodeAttribute ).toInt();

    if ( r->error() == QNetworkReply::OperationCanceledError )
    {
      serverMsg = sSyncCanceledMessage;
    }
    else
    {
      const QByteArray data = r->readAll();
      serverMsg = extractServerErrorMsg( data );
      serverErrorCode = extractServerErrorCode( data );
      error = SynchronizationError::errorType( httpCode, serverMsg, serverErrorCode );
    }

    CoreUtils::log( "push " + projectFullName, QStringLiteral( "FAILED - %1. %2" ).arg( r->errorString(), serverMsg ) );

    transaction.replyPushStart->deleteLater();
    transaction.replyPushStart = nullptr;

    if ( error == SynchronizationError::ErrorType::StorageLimitHit )
    {
      const QList<MerginFile> files = transaction.pushQueue;
      qreal uploadSize = 0;
      for ( const MerginFile &file : files )
      {
        uploadSize += file.size;
      }
      emit storageLimitReached( uploadSize );

      // remove project if it was first time sync - migration
      if ( transaction.isInitialPush )
      {
        QString projectNamespace;
        QString projectName;
        extractProjectName( projectFullName, projectNamespace, projectName );

        detachProjectFromMergin( projectNamespace, projectName, false );
        deleteProject( projectNamespace, projectName, false );
      }
    }
    else
    {
      emit networkErrorOccurred( serverMsg, QStringLiteral( "Mergin API error: pushStartReply" ), httpCode, projectFullName, serverErrorCode );
    }
    finishTransaction( projectFullName, false );
  }
}

void MerginApi::pushStartV2ReplyFinished()
{
  QNetworkReply *r = qobject_cast<QNetworkReply *>( sender() );
  Q_ASSERT( r );

  const QString projectFullName = r->request().attribute( static_cast<QNetworkRequest::Attribute>( AttrProjectFullName ) ).toString();

  Q_ASSERT( mTransactionalStatus.contains( projectFullName ) );
  TransactionStatus &transaction = mTransactionalStatus[projectFullName];
  Q_ASSERT( r == transaction.replyPushStart );

  transaction.replyPushStart->deleteLater();
  transaction.replyPushStart = nullptr;

  //
  // There are multiple possible outcomes here:
  //  - no error (204): we continue with push
  //  - temporary error (409): we still continue with push
  //  - permanent error (500, 403, storage limit hit and similar): we stop push and abort
  //

  if ( r->error() != QNetworkReply::NoError )
  {
    QString serverMsg;
    QString serverErrorCode;
    QString serverErrorDesc;
    SynchronizationError::ErrorType error = SynchronizationError::ErrorType::NoError;
    const int httpErrorCode = r->attribute( QNetworkRequest::HttpStatusCodeAttribute ).toInt();

    if ( r->error() == QNetworkReply::OperationCanceledError )
    {
      serverMsg = sSyncCanceledMessage;
    }
    else
    {
      const QByteArray data = r->readAll();
      serverMsg = extractServerErrorMsg( data );
      serverErrorCode = extractServerErrorCode( data );
      serverErrorDesc = extractServerErrorDescription( data ).isEmpty() ? QStringLiteral( "no description" ) : extractServerErrorDescription( data );
      error = SynchronizationError::errorType( httpErrorCode, serverMsg, serverErrorCode );
    }

    if ( !SynchronizationError::isPermanent( error ) )
    {
      CoreUtils::log( "push " + projectFullName, QStringLiteral( "Push check received temporary error: %1, continuing further with push" ).arg( serverErrorCode ) );
    }
    else
    {
      CoreUtils::log( "push " + projectFullName, QStringLiteral( "CHECK FAILED: %1, %2, %3, %4, %5" ).arg( serverErrorCode, r->errorString(), serverMsg, serverErrorDesc, QVariant( httpErrorCode ).toString() ) );

      if ( error == SynchronizationError::ErrorType::StorageLimitHit )
      {
        const QList<MerginFile> files = transaction.pushQueue;
        qreal uploadSize = 0;
        for ( const MerginFile &file : files )
        {
          uploadSize += file.size;
        }
        emit storageLimitReached( uploadSize );

        // remove project if it was first time sync - migration
        if ( transaction.isInitialPush )
        {
          QString projectNamespace, projectName;
          extractProjectName( projectFullName, projectNamespace, projectName );

          detachProjectFromMergin( projectNamespace, projectName, false );
          deleteProject( projectNamespace, projectName, false );
        }
      }
      else
      {
        emit networkErrorOccurred( serverMsg, QStringLiteral( "Mergin API error: pushStart" ), httpErrorCode, projectFullName, serverErrorCode );
      }

      finishTransaction( projectFullName, false );

      return;
    }
  }

  if ( transaction.pushQueue.isEmpty() )
  {
    // we do not upload anything, just remove, let's skip to creating the version directly
    CoreUtils::log( "push " + projectFullName, QStringLiteral( "Nothing to upload, skipping to create new version" ) );

    pushV2Finish( projectFullName );
    return;
  }

  MerginFile file = transaction.pushQueue.first();
  pushFile( projectFullName, file );

  emit pushFilesStarted();
}

void MerginApi::pushV2FileReplyFinished()
{
  QNetworkReply *r = qobject_cast<QNetworkReply *>( sender() );
  Q_ASSERT( r );

  QString projectFullName = r->request().attribute( static_cast<QNetworkRequest::Attribute>( AttrProjectFullName ) ).toString();
  const int chunkNo = r->request().attribute( static_cast<QNetworkRequest::Attribute>( AttrChunkNo ) ).toInt();
  const qint64 chunkSize = r->request().attribute( static_cast<QNetworkRequest::Attribute>( AttrChunkSize ) ).value<qint64>();
  Q_ASSERT( chunkNo >= 0 );

  Q_ASSERT( mTransactionalStatus.contains( projectFullName ) );
  TransactionStatus &transaction = mTransactionalStatus[projectFullName];
  Q_ASSERT( r == transaction.replyPushFile );

  QString chunkID;

  if ( r->error() != QNetworkReply::NoError )
  {
    QString serverMsg;
    if ( r->error() == QNetworkReply::OperationCanceledError )
    {
      serverMsg = sSyncCanceledMessage;
    }
    else
    {
      serverMsg = extractServerErrorMsg( r->readAll() );
    }

    CoreUtils::log( "push " + projectFullName, QStringLiteral( "FAILED - %1. %2" ).arg( r->errorString(), serverMsg ) );

    const int httpCode = r->attribute( QNetworkRequest::HttpStatusCodeAttribute ).toInt();
    emit networkErrorOccurred( serverMsg, QStringLiteral( "Mergin API error: pushFile" ), httpCode, projectFullName );

    transaction.replyPushFile->deleteLater();
    transaction.replyPushFile = nullptr;

    finishTransaction( projectFullName, false );
    return;
  }

  transaction.replyPushFile->deleteLater();
  transaction.replyPushFile = nullptr;

  transaction.transferedSize += chunkSize;
  emit syncProjectStatusChanged( projectFullName, transaction.transferedSize / transaction.totalSize );

  MerginFile processedFile = transaction.pushQueue.first();

  QJsonDocument resp = QJsonDocument::fromJson( r->readAll() );
  if ( !resp.isObject() )
  {
    // Invalid response from the server, abort push, this should not happen though...
    CoreUtils::log( "push " + projectFullName, QStringLiteral( "FAIL - Received invalid response from chunk upload, aborting..." ) );
    finishTransaction( projectFullName, false );
  }

  // let's store the uploaded chunk details
  QJsonObject obj = resp.object();

  FileChunkV2 chunk; // todo: do we even need the structure?
  chunk.id = obj.value( "id" ).toString();
  chunk.valid_until = obj.value( "valid_until" ).toVariant().toDateTime();

  bool found = false;

  // let's try to find the file in the list of added files
  for ( MerginFile &merginFile : transaction.pushChanges.added )
  {
    if ( merginFile.path == processedFile.path )
    {
      found = true;

      if ( chunkNo >= 0 && chunkNo < merginFile.chunks.count() )
      {
        Q_ASSERT( merginFile.chunks[chunkNo] == sTempChunkId );
        merginFile.chunks[chunkNo] = chunk.id;
      }
      else
      {
        // something terrible must have happened!
        CoreUtils::log( "push " + projectFullName, QStringLiteral( "PROBLEM! Could not identify chunk index in added files.." ) );
        finishTransaction( projectFullName, false ); // todo: is any cleanup needed?
      }

      break;
    }
  }

  if ( !found )
  {
    // let's try to find the file in the list of updated files, it must be there then
    for ( MerginFile &merginFile : transaction.pushChanges.updated )
    {
      if ( merginFile.path == processedFile.path )
      {
        found = true;

        if ( chunkNo >= 0 && chunkNo < merginFile.chunks.count() )
        {
          Q_ASSERT( merginFile.chunks[chunkNo] == sTempChunkId );
          merginFile.chunks[chunkNo] = chunk.id;
        }
        else
        {
          // something terrible must have happened!
          CoreUtils::log( "push " + projectFullName, QStringLiteral( "PROBLEM! Could not identify chunk index in updated files.." ) );
          finishTransaction( projectFullName, false );
        }

        break;
      }
    }
  }

  if ( !found )
  {
    // something terrible must have happened!
    CoreUtils::log( "push " + projectFullName, QStringLiteral( "PROBLEM! Could not identify chunk.." ) );
  }
  Q_ASSERT( found );

  CoreUtils::log( "push " + projectFullName, QStringLiteral( "Uploading file: %1, chunk %2/%3 successful, received id: %4, valid until: %5" ).arg( processedFile.path ).arg( chunkNo + 1 ).arg( processedFile.chunks.count() ).arg( chunk.id ).arg( chunk.valid_until.toString() ) );

  bool fileFullyUploaded = chunkNo == ( processedFile.chunks.size() - 1 );

  if ( fileFullyUploaded )
  {
    // TODO: in order to reuse chunks, we need to store them here somewhere

    transaction.pushQueue.removeFirst();

    CoreUtils::log( "push " + projectFullName, QStringLiteral( "File %1 is fully uploaded %2" ).arg( processedFile.path ).arg( ( !processedFile.diffName.isEmpty() ? "via diff" : "" ) ) );

    if ( !transaction.pushQueue.isEmpty() )
    {
      MerginFile nextFile = transaction.pushQueue.first();
      pushFile( projectFullName, nextFile );
    }
    else
    {
      pushV2Finish( projectFullName );
    }
  }
  else
  {
    pushFile( projectFullName, processedFile, chunkNo + 1 );
  }
}

void MerginApi::pushFileReplyFinished()
{
  QNetworkReply *r = qobject_cast<QNetworkReply *>( sender() );
  Q_ASSERT( r );

  QString projectFullName = r->request().attribute( static_cast<QNetworkRequest::Attribute>( AttrProjectFullName ) ).toString();
  const int chunkNo = r->request().attribute( static_cast<QNetworkRequest::Attribute>( AttrChunkNo ) ).toInt();
  const qint64 chunkSize = r->request().attribute( static_cast<QNetworkRequest::Attribute>( AttrChunkSize ) ).value<qint64>();
  Q_ASSERT( chunkNo >= 0 );

  Q_ASSERT( mTransactionalStatus.contains( projectFullName ) );
  TransactionStatus &transaction = mTransactionalStatus[projectFullName];
  Q_ASSERT( r == transaction.replyPushFile );

  QStringList params = ( r->url().toString().split( "/" ) );
  QString transactionUUID = params.at( params.length() - 2 );
  Q_ASSERT( transactionUUID == transaction.transactionUUID );

  QString chunkID = params.at( params.length() - 1 );

  if ( r->error() == QNetworkReply::NoError )
  {
    transaction.replyPushFile->deleteLater();
    transaction.replyPushFile = nullptr;

    transaction.transferedSize += chunkSize;
    emit syncProjectStatusChanged( projectFullName, transaction.transferedSize / transaction.totalSize );

    MerginFile processedFile = transaction.pushQueue.first();
    CoreUtils::log( "push " + projectFullName, QStringLiteral( "Uploaded successfully: " ) + chunkID );

    Q_ASSERT( chunkNo < processedFile.chunks.count() );

    bool fileFullyUploaded = chunkNo == ( processedFile.chunks.count() - 1 );

    if ( fileFullyUploaded )
    {
      transaction.pushQueue.removeFirst();
      CoreUtils::log( "push " + projectFullName, QStringLiteral( "File %1 is fully uploaded %2" ).arg( processedFile.path ).arg( !processedFile.diffName.isEmpty() ? "via diff" : "" ) );

      if ( !transaction.pushQueue.isEmpty() )
      {
        MerginFile nextFile = transaction.pushQueue.first();
        pushFile( projectFullName, nextFile );
      }
      else
      {
        pushFinish( projectFullName, transactionUUID );
      }
    }
    else
    {
      pushFile( projectFullName, processedFile, chunkNo + 1 );
    }
  }
  else
  {
    QString serverMsg;
    QString serverErrorCode;

    if ( r->error() == QNetworkReply::OperationCanceledError )
    {
      serverMsg = sSyncCanceledMessage;
    }
    else
    {
      const QByteArray data = r->readAll();
      serverMsg = extractServerErrorMsg( data );
      serverErrorCode = extractServerErrorCode( data );
    }

    CoreUtils::log( "push " + projectFullName, QStringLiteral( "FAILED - %1. %2" ).arg( r->errorString(), serverMsg ) );

    const int httpCode = r->attribute( QNetworkRequest::HttpStatusCodeAttribute ).toInt();
    emit networkErrorOccurred( serverMsg, QStringLiteral( "Mergin API error: pushFile" ), httpCode, projectFullName, serverErrorCode );

    transaction.replyPushFile->deleteLater();
    transaction.replyPushFile = nullptr;

    finishTransaction( projectFullName, false );
  }
}

void MerginApi::pullInfoReplyFinished()
{
  QNetworkReply *r = qobject_cast<QNetworkReply *>( sender() );
  Q_ASSERT( r );

  QString projectFullName = r->request().attribute( static_cast<QNetworkRequest::Attribute>( AttrProjectFullName ) ).toString();

  Q_ASSERT( mTransactionalStatus.contains( projectFullName ) );
  TransactionStatus &transaction = mTransactionalStatus[projectFullName];
  Q_ASSERT( r == transaction.replyPullProjectInfo );

  if ( r->error() == QNetworkReply::NoError )
  {
    QByteArray data = r->readAll();
    CoreUtils::log( "pull " + projectFullName, QStringLiteral( "Downloaded project info." ) );

    transaction.replyPullProjectInfo->deleteLater();
    transaction.replyPullProjectInfo = nullptr;

    prepareProjectPull( projectFullName, data );
  }
  else
  {
    const QByteArray data = r->readAll();
    QString serverMsg = extractServerErrorMsg( data );
    if ( r->error() == QNetworkReply::OperationCanceledError )
      serverMsg = sSyncCanceledMessage;

    QString message = QStringLiteral( "Network API error: %1(): %2" ).arg( QStringLiteral( "projectInfo" ), r->errorString() );
    CoreUtils::log( "pull " + projectFullName, QStringLiteral( "FAILED - %1" ).arg( message ) );

    const int httpCode = r->attribute( QNetworkRequest::HttpStatusCodeAttribute ).toInt();
    const QString serverErrorCode = extractServerErrorCode( data );
    emit networkErrorOccurred( serverMsg, QStringLiteral( "Mergin API error: pullInfo" ), httpCode, projectFullName, serverErrorCode );

    transaction.replyPullProjectInfo->deleteLater();
    transaction.replyPullProjectInfo = nullptr;

    finishTransaction( projectFullName, false );
  }
}

void MerginApi::prepareProjectPull( const QString &projectFullName, const QByteArray &data )
{
  Q_ASSERT( mTransactionalStatus.contains( projectFullName ) );
  TransactionStatus &transaction = mTransactionalStatus[projectFullName];

  MerginProjectMetadata serverProject = MerginProjectMetadata::fromJson( data );

  transaction.projectMetadata = data;
  transaction.version = serverProject.version;

  LocalProject projectInfo = mLocalProjects.projectFromMerginName( projectFullName );
  if ( projectInfo.isValid() )
  {
    transaction.projectDir = projectInfo.projectDir;

    // do not continue if we are already on the latest version
    if ( projectInfo.localVersion != -1 && projectInfo.localVersion == serverProject.version )
    {
      emit projectAlreadyOnLatestVersion( projectFullName );
      CoreUtils::log( QStringLiteral( "Pull %1" ).arg( projectFullName ), QStringLiteral( "Project is already on the latest version: %1" ).arg( serverProject.version ) );

      return finishTransaction( projectFullName, false );
    }
  }
  else
  {
    QString projectNamespace;
    QString projectName;
    extractProjectName( projectFullName, projectNamespace, projectName );

    // remove any leftover temp files that could be created from previous unsuccessful download
    removeProjectsTempFolder( projectNamespace, projectName );

    // project has not been downloaded yet - we need to create a directory for it
    transaction.projectDir = CoreUtils::createUniqueProjectDirectory( mDataDir, projectName );
    transaction.firstTimeDownload = true;

    // create file indicating first time download in progress
    QString downloadInProgressFilePath = CoreUtils::downloadInProgressFilePath( transaction.projectDir );
    createPathIfNotExists( downloadInProgressFilePath );
    if ( !CoreUtils::createEmptyFile( downloadInProgressFilePath ) )
    {
      CoreUtils::log( QStringLiteral( "pull %1" ).arg( projectFullName ), "Unable to create temporary download in progress file" );
    }

    CoreUtils::log( "pull " + projectFullName, QStringLiteral( "First time download - new directory: " ) + transaction.projectDir );
  }

  Q_ASSERT( !transaction.projectDir.isEmpty() );  // that would mean we do not have entry -> fail getting local files

  if ( !transaction.ignoreSelectiveSync )
  {
    prepareSelectiveSyncConfig( projectFullName );
  }
  else
  {
    startProjectPull( projectFullName );
  }
}

void MerginApi::startProjectPull( const QString &projectFullName )
{
  Q_ASSERT( mTransactionalStatus.contains( projectFullName ) );
  TransactionStatus &transaction = mTransactionalStatus[projectFullName];

  QList<MerginFile> localFiles = getLocalProjectFiles( transaction.projectDir + "/" );
  MerginProjectMetadata serverProject = MerginProjectMetadata::fromJson( transaction.projectMetadata );
  MerginProjectMetadata oldServerProject = MerginProjectMetadata::fromCachedJson( transaction.projectDir + "/" + sMetadataFile );
  SelectiveSyncConfig oldTransactionConfig = SelectiveSyncConfig::fromFile( transaction.projectDir + "/" + sSelectiveSyncConfigFile );

  CoreUtils::log( "pull " + projectFullName, QStringLiteral( "Updating from version %1 to version %2" )
                  .arg( oldServerProject.version ).arg( serverProject.version ) );

  transaction.diff = compareProjectFiles(
                       oldServerProject.files,
                       serverProject.files,
                       localFiles,
                       transaction.projectDir,
                       !transaction.ignoreSelectiveSync,
                       transaction.selectiveSync,
                       oldTransactionConfig );

  CoreUtils::log( "pull " + projectFullName, transaction.diff.dump() );

  for ( QString filePath : transaction.diff.remoteAdded )
  {
    MerginFile file = serverProject.fileInfo( filePath );
    QList<DownloadQueueItem> items = itemsForFileChunks( file, transaction.version );
    transaction.pullTasks << PullTask( PullTask::Copy, filePath, items );
    transaction.gpkgSchemaChanged = true;
  }

  for ( QString filePath : transaction.diff.remoteUpdated )
  {
    MerginFile file = serverProject.fileInfo( filePath );

    // for diffable files - download and apply to the basefile (without rebase)
    if ( isFileDiffable( filePath ) && file.pullCanUseDiff )
    {
      QList<DownloadQueueItem> items = itemsForFileDiffs( file );
      transaction.pullTasks << PullTask( PullTask::ApplyDiff, filePath, items );
    }
    else
    {
      QList<DownloadQueueItem> items = itemsForFileChunks( file, transaction.version );
      transaction.pullTasks << PullTask( PullTask::Copy, filePath, items );
      transaction.gpkgSchemaChanged = true;
    }
  }

  // also download files which were changed both on the server and locally (the local version will be renamed as conflicting copy)
  for ( QString filePath : transaction.diff.conflictRemoteUpdatedLocalUpdated )
  {
    MerginFile file = serverProject.fileInfo( filePath );

    // for diffable files - download and apply to the basefile (will also do rebase)
    if ( isFileDiffable( filePath ) && file.pullCanUseDiff )
    {
      QList<DownloadQueueItem> items = itemsForFileDiffs( file );
      transaction.pullTasks << PullTask( PullTask::ApplyDiff, filePath, items );
    }
    else
    {
      QList<DownloadQueueItem> items = itemsForFileChunks( file, transaction.version );
      transaction.pullTasks << PullTask( PullTask::CopyConflict, filePath, items );
      transaction.gpkgSchemaChanged = true;
    }
  }

  // also download files which were added both on the server and locally (the local version will be renamed as conflicting copy)
  for ( QString filePath : transaction.diff.conflictRemoteAddedLocalAdded )
  {
    MerginFile file = serverProject.fileInfo( filePath );
    QList<DownloadQueueItem> items = itemsForFileChunks( file, transaction.version );
    transaction.pullTasks << PullTask( PullTask::CopyConflict, filePath, items );
    transaction.gpkgSchemaChanged = true;
  }

  // schedule removed files to be deleted
  for ( QString filePath : transaction.diff.remoteDeleted )
  {
    transaction.pullTasks << PullTask( PullTask::Delete, filePath, QList<DownloadQueueItem>() );
  }

  // prepare the download queue
  for ( const PullTask &item : transaction.pullTasks )
  {
    transaction.downloadQueue << item.data;
  }

  qint64 totalSize = 0;
  for ( const DownloadQueueItem &item : transaction.downloadQueue )
  {
    totalSize += item.size;
  }
  transaction.totalSize = totalSize;

  // order download queue from the largest to smallest chunks to better
  // work with parallel downloads
  std::sort(
    transaction.downloadQueue.begin(), transaction.downloadQueue.end(),
    []( const DownloadQueueItem & a, const DownloadQueueItem & b )
  {
    return a.size > b.size;
  }
  );

  CoreUtils::log( "pull " + projectFullName, QStringLiteral( "%1 of available device storage, %2 of total device storage" )
                  .arg( CoreUtils::getAvailableDeviceStorage() )
                  .arg( CoreUtils::getTotalDeviceStorage() ) );

  CoreUtils::log( "pull " + projectFullName, QStringLiteral( "%1 update tasks, %2 items to download (total size %3 bytes)" )
                  .arg( transaction.pullTasks.count() )
                  .arg( transaction.downloadQueue.count() )
                  .arg( transaction.totalSize ) );

  emit pullFilesStarted();

  if ( transaction.downloadQueue.isEmpty() )
  {
    finalizeProjectPull( projectFullName );
  }
  else
  {
    while ( transaction.replyPullItems.count() < 5 && !transaction.downloadQueue.isEmpty() )
    {
      downloadNextItem( projectFullName );
    }
  }
}

void MerginApi::prepareSelectiveSyncConfig( const QString &projectFullName, bool downloaded )
{
  Q_ASSERT( mTransactionalStatus.contains( projectFullName ) );
  TransactionStatus &transaction = mTransactionalStatus[projectFullName];

  MerginProjectMetadata newServerVersion = MerginProjectMetadata::fromJson( transaction.projectMetadata );

  const auto res = std::find_if( newServerVersion.files.begin(), newServerVersion.files.end(), []( const MerginFile & file )
  {
    return file.path == sSelectiveSyncConfigFile;
  } );
  bool serverContainsConfig = res != newServerVersion.files.end();

  if ( serverContainsConfig )
  {
    if ( !downloaded )
    {
      // we should have server config but we do not have it yet
      return requestSelectiveSyncConfig( projectFullName );
    }
  }

  MerginProjectMetadata oldServerVersion = MerginProjectMetadata::fromCachedJson( transaction.projectDir + "/" + sMetadataFile );

  const auto resOld = std::find_if( oldServerVersion.files.begin(), oldServerVersion.files.end(), []( const MerginFile & file )
  {
    return file.path == sSelectiveSyncConfigFile;
  } );

  bool previousVersionContainedConfig = ( resOld != oldServerVersion.files.end() ) && !transaction.firstTimeDownload;

  if ( !transaction.selectiveSync.isValid )
  {
    // if transaction's config is not valid (or missing), consider it as deleted
    transaction.selectiveSync.downloadMissingFiles = true;
    CoreUtils::log( "Selective sync", "No config detected" );
  }
  else if ( serverContainsConfig && previousVersionContainedConfig )
  {
    // config was there, check if there are changes
    QString newChk = newServerVersion.fileInfo( sSelectiveSyncConfigFile ).checksum;
    QString oldChk = oldServerVersion.fileInfo( sSelectiveSyncConfigFile ).checksum;

    if ( newChk == oldChk )
    {
      // config files are the same
    }
    else
    {
      // config was changed, but what changed?
      SelectiveSyncConfig oldConfig = SelectiveSyncConfig::fromFile( transaction.projectDir + "/" + MerginApi::sSelectiveSyncConfigFile );

      if ( oldConfig.enabled != transaction.selectiveSync.enabled )
      {
        // selective sync was enabled/disabled
        if ( transaction.selectiveSync.enabled )
        {
          CoreUtils::log( "Selective sync", "Selective sync has been enabled" );
        }
        else
        {
          CoreUtils::log( "Selective sync", "Selective sync has been disabled, downloading missing files." );
          transaction.selectiveSync.downloadMissingFiles = true;
        }
      }
      else if ( oldConfig.dir != transaction.selectiveSync.dir )
      {
        CoreUtils::log( "Selective sync", "Selective sync directory has changed, downloading missing files." );
        transaction.selectiveSync.downloadMissingFiles = true;
      }
      else
      {
        CoreUtils::log( "Selective sync", "Unknown change in config file, continuing with latest version." );
      }
    }
  }
  else if ( serverContainsConfig ) // and previous project version did not
  {
    CoreUtils::log( "Selective sync", "Detected new config file." );
  }
  else if ( previousVersionContainedConfig ) // and current project version does not
  {
    CoreUtils::log( "Selective sync", "Config file was removed, downloading missing files." );
    transaction.selectiveSync.downloadMissingFiles = true;
  }
  else // no config in last versions
  {
    // pull like without config
    transaction.selectiveSync.enabled = false;
  }

  startProjectPull( projectFullName );
}

void MerginApi::requestSelectiveSyncConfig( const QString &projectFullName )
{
  Q_ASSERT( mTransactionalStatus.contains( projectFullName ) );
  TransactionStatus &transaction = mTransactionalStatus[projectFullName];

  QUrl url( mApiRoot + QStringLiteral( "/v1/project/raw/" ) + projectFullName );
  QUrlQuery query;

  query.addQueryItem( "file", sSelectiveSyncConfigFile.toUtf8().toPercentEncoding() );
  query.addQueryItem( "version", QStringLiteral( "v%1" ).arg( transaction.version ) );
  url.setQuery( query );

  QNetworkRequest request = getDefaultRequest();
  request.setUrl( url );
  request.setAttribute( static_cast<QNetworkRequest::Attribute>( AttrProjectFullName ), projectFullName );

  Q_ASSERT( !transaction.replyPullServerConfig );
  transaction.replyPullServerConfig = mManager->get( request );
  connect( transaction.replyPullServerConfig, &QNetworkReply::finished, this, &MerginApi::cacheSelectiveSyncConfig );

  CoreUtils::log( "pull " + projectFullName, QStringLiteral( "Requesting selective sync config: " ) + url.toString() );
}

QList<DownloadQueueItem> MerginApi::itemsForFileChunks( const MerginFile &file, int version )
{
  QList<DownloadQueueItem> lst;
  qint64 from = 0;
  while ( from < file.size )
  {
    qint64 size = qMin( MerginApi::UPLOAD_CHUNK_SIZE, file.size - from );
    lst << DownloadQueueItem( file.path, size, version, from, from + size - 1 );
    from += size;
  }
  return lst;
}

QList<DownloadQueueItem> MerginApi::itemsForFileDiffs( const MerginFile &file )
{
  QList<DownloadQueueItem> items;
  // download diffs instead of full download of gpkg file from server
  for ( const auto &d : file.pullDiffFiles )
  {
    items << DownloadQueueItem( file.path, d.second, d.first, -1, -1, true );
  }
  return items;
}

void MerginApi::pushFinishReplyFinished()
{
  QNetworkReply *r = qobject_cast<QNetworkReply *>( sender() );
  Q_ASSERT( r );

  QString projectFullName = r->request().attribute( static_cast<QNetworkRequest::Attribute>( AttrProjectFullName ) ).toString();

  Q_ASSERT( mTransactionalStatus.contains( projectFullName ) );
  TransactionStatus &transaction = mTransactionalStatus[projectFullName];
  Q_ASSERT( r == transaction.replyPushFinish );

  if ( r->error() == QNetworkReply::NoError )
  {
    Q_ASSERT( mTransactionalStatus.contains( projectFullName ) );
    QByteArray data = r->readAll();
    CoreUtils::log( "push " + projectFullName, QStringLiteral( "Push finish accepted" ) );

    transaction.replyPushFinish->deleteLater();
    transaction.replyPushFinish = nullptr;

    transaction.projectMetadata = data; // WATCH out, we are now overwriting what we had there before with the new project detail!!!
    transaction.version = MerginProjectMetadata::fromJson( data ).version; // WATCH out, we are now overwriting what we had there before with the new project detail!!!

    // new diffable files are supposed to have their basefile copies in .mergin
    for ( QString filePath : transaction.diff.localAdded )
    {
      if ( MerginApi::isFileDiffable( filePath ) )
      {
        QString basefile = transaction.projectDir + "/.mergin/" + filePath;
        createPathIfNotExists( basefile );

        QString sourcePath = transaction.projectDir + "/" + filePath;
        if ( !QFile::copy( sourcePath, basefile ) )
        {
          CoreUtils::log( "push " + projectFullName, "failed to copy new basefile for: " + filePath );
        }
      }
    }

    // clean up diff-related files
    for ( const MerginFile &merginFile : transaction.pushChanges.updated )
    {
      if ( merginFile.diffName.isEmpty() )
      {
        continue;
      }

      QString diffPath = transaction.projectDir + "/.mergin/" + merginFile.diffName;

      // update basefile (unmodified file that should be equivalent to the server)
      QString basePath = transaction.projectDir + "/.mergin/" + merginFile.path;
      bool res = GeodiffUtils::applyChangeset( basePath, diffPath );
      if ( res )
      {
        CoreUtils::log( "push " + projectFullName, QString( "Applied %1 to base file of %2" ).arg( merginFile.diffName, merginFile.path ) );
      }
      else
      {
        CoreUtils::log( "push " + projectFullName, QString( "Failed to apply changeset %1 to basefile %2 - error %3" ).arg( diffPath ).arg( basePath ).arg( res ) );
      }

      // remove temporary diff files
      if ( !QFile::remove( diffPath ) )
        CoreUtils::log( "push " + projectFullName, "Failed to remove diff: " + diffPath );
    }

    finishTransaction( projectFullName, true );
  }
  else
  {
    QString serverMsg;
    QString serverErrorCode;
    QString serverErrorDesc = QStringLiteral( "no description" );

    if ( r->error() == QNetworkReply::OperationCanceledError )
    {
      serverMsg = sSyncCanceledMessage;
    }
    else
    {
      const QByteArray data = r->readAll();
      serverMsg = extractServerErrorMsg( data );
      serverErrorCode = extractServerErrorCode( data );
      const QString desc = extractServerErrorDescription( data );
      if ( !desc.isEmpty() )
      {
        serverErrorDesc = desc;
      }
    }

    const QString message = QStringLiteral( "Network API error: %1(): %2. %3, %4" ).arg( QStringLiteral( "pushFinish" ), r->errorString(), serverMsg, serverErrorDesc );
    CoreUtils::log( "push " + projectFullName, QStringLiteral( "FAILED - %1" ).arg( message ) );

    const int httpCode = r->attribute( QNetworkRequest::HttpStatusCodeAttribute ).toInt();
    const SynchronizationError::ErrorType error = SynchronizationError::errorType( httpCode, serverMsg, serverErrorCode );
    if ( SynchronizationError::isPermanent( error ) )
    {
      emit networkErrorOccurred( serverMsg, QStringLiteral( "Mergin API error: pushFinish" ), httpCode, projectFullName, serverErrorCode );
    }

    // remove temporary diff files
    for ( const MerginFile &merginFile : transaction.pushChanges.updated )
    {
      if ( merginFile.diffName.isEmpty() )
      {
        continue;
      }
      const QString diffPath = transaction.projectDir + "/.mergin/" + merginFile.diffName;
      if ( !QFile::remove( diffPath ) )
      {
        CoreUtils::log( "push " + projectFullName, "Failed to remove diff: " + diffPath );
      }
    }

    transaction.replyPushFinish->deleteLater();
    transaction.replyPushFinish = nullptr;

    finishTransaction( projectFullName, false );
  }
}

void MerginApi::pushCancelReplyFinished()
{
  QNetworkReply *r = qobject_cast<QNetworkReply *>( sender() );
  Q_ASSERT( r );

  QString projectFullName = r->request().attribute( static_cast<QNetworkRequest::Attribute>( AttrProjectFullName ) ).toString();

  if ( r->error() == QNetworkReply::NoError )
  {
    CoreUtils::log( "push " + projectFullName, QStringLiteral( "Transaction canceled" ) );
  }
  else
  {
    QString serverMsg = extractServerErrorMsg( r->readAll() );
    QString message = QStringLiteral( "Network API error: %1(): %2. %3" ).arg( QStringLiteral( "uploadCancel" ), r->errorString(), serverMsg );
    CoreUtils::log( "push " + projectFullName, QStringLiteral( "FAILED - %1" ).arg( message ) );
  }

  emit pushCanceled( projectFullName, r->error() == QNetworkReply::NoError );

  r->deleteLater();
}

void MerginApi::getUserInfoFinished()
{
  QNetworkReply *r = qobject_cast<QNetworkReply *>( sender() );
  Q_ASSERT( r );

  if ( r->error() == QNetworkReply::NoError )
  {
    CoreUtils::log( "user info", QStringLiteral( "Success" ) );
    const QJsonDocument doc = QJsonDocument::fromJson( r->readAll() );
    if ( doc.isObject() )
    {
      const QJsonObject docObj = doc.object();
      mUserInfo->setFromJson( docObj );
      if ( mServerType == MerginServerType::OLD )
      {
        mWorkspaceInfo->setFromJson( docObj );
      }

      switch ( mUserAuth->authMethod() )
      {
        case MerginUserAuth::AuthMethod::SSO:
          mUserAuth->blockSignals( true );
          mUserAuth->setLogin( mUserInfo->email() );
          mUserAuth->saveData();
          mUserAuth->blockSignals( false );
          break;
        case MerginUserAuth::AuthMethod::Password:
          break;
      }
    }
  }
  else
  {
    QString serverMsg = extractServerErrorMsg( r->readAll() );
    QString message = QStringLiteral( "Network API error: %1(): %2. %3" ).arg( QStringLiteral( "getUserInfo" ), r->errorString(), serverMsg );
    CoreUtils::log( "user info", QStringLiteral( "FAILED - %1" ).arg( message ) );

    // This is an ugly fix for #3261: if the user was logged in, but the token was already expired
    // (e.g. when starting the app the next day), the flow of network requests and handlers gets
    // confused because of mAuthLoopEvent involved when re-authenticating user to get new token.
    // We end up requesting user info even with expired token, which of course fails with HTTP code 401
    // and user gets "Authentication information is missing or invalid." notification - this code
    // prevents that. The correct solution is to get rid of the QEventLoop and to have more rigorous
    // flow of network requests.
    static bool firstTimeExpiredTokenAnd401 = true;
    if ( firstTimeExpiredTokenAnd401 && r->attribute( QNetworkRequest::HttpStatusCodeAttribute ) == 401 &&
         !mUserAuth->authToken().isEmpty() && mUserAuth->tokenExpiration() < QDateTime().currentDateTimeUtc() )
    {
      firstTimeExpiredTokenAnd401 = false;
    }
    else
    {
      emit networkErrorOccurred( serverMsg, QStringLiteral( "Mergin API error: getUserInfo" ) );
    }
  }

  emit userInfoReplyFinished();

  r->deleteLater();
}

void MerginApi::getWorkspaceInfoReplyFinished()
{
  QNetworkReply *r = qobject_cast<QNetworkReply *>( sender() );
  Q_ASSERT( r );

  if ( r->error() == QNetworkReply::NoError )
  {
    CoreUtils::log( "workspace info", QStringLiteral( "Success" ) );
    QJsonDocument doc = QJsonDocument::fromJson( r->readAll() );
    if ( doc.isObject() )
    {
      QJsonObject docObj = doc.object();
      mWorkspaceInfo->setFromJson( docObj );

      emit getWorkspaceInfoFinished();
    }
  }
  else
  {
    QString serverMsg = extractServerErrorMsg( r->readAll() );
    QString message = QStringLiteral( "Network API error: %1(): %2. %3" ).arg( QStringLiteral( "getWorkspaceInfo" ), r->errorString(), serverMsg );
    CoreUtils::log( "workspace info", QStringLiteral( "FAILED - %1" ).arg( message ) );
    mWorkspaceInfo->clear();
    emit networkErrorOccurred( serverMsg, QStringLiteral( "Mergin API error: getWorkspaceInfo" ) );
  }

  r->deleteLater();
}

bool MerginApi::hasLocalChanges(
  const QList<MerginFile> &oldServerFiles,
  const QList<MerginFile> &localFiles,
  const QString &projectDir,
  const SelectiveSyncConfig config
)
{
  QList<MerginFile> resolvedOldServerFiles;

  if ( config.isValid ) // if a config was set, selective sync is supported  -- not true, we should just always use the config if it is there
  {
    for ( const MerginFile &file : oldServerFiles )
    {
      if ( !excludeFromSync( file.path, config ) )
        resolvedOldServerFiles.append( file );
    }
  }
  else
  {
    resolvedOldServerFiles = oldServerFiles;
  }

  if ( localFiles.count() != resolvedOldServerFiles.count() ) //TODO: this is most likely problematic when selective sync is enabled, but the mobile app has some images cached from before!
  {
    return true;
  }

  QHash<QString, MerginFile> oldServerFilesMap;

  for ( const MerginFile &file : resolvedOldServerFiles )
  {
    oldServerFilesMap.insert( file.path, file );
  }

  for ( const MerginFile &localFile : localFiles )
  {
    QString filePath = localFile.path;
    bool hasOldServer = oldServerFilesMap.contains( localFile.path );

    if ( !hasOldServer )
    {
      // L-A
      return true;
    }
    else
    {
      const QString chkOld = oldServerFilesMap.value( localFile.path ).checksum;
      const QString chkLocal = localFile.checksum;

      if ( chkOld != chkLocal )
      {
        if ( isFileDiffable( filePath ) )
        {
          // we need to do a diff here to figure out whether the file is actually changed or not
          // because the real content may be the same although the checksums do not match
          // e.g. when GPKG is opened, its header is updated and therefore lastModified timestamp/checksum is updated as well.
          if ( GeodiffUtils::hasPendingChanges( projectDir, filePath ) )
          {
            // L-U
            return true;
          }
        }
        else
        {
          // L-U
          return true;
        }
      }
    }
  }

  // We know that the number of local files and old server is the same
  // And also that all local files has old file counterpart
  // So it is not possible that there is deleted local file at this point.
  return false;
}

ProjectDiff MerginApi::compareProjectFiles(
  const QList<MerginFile> &oldServerFiles,
  const QList<MerginFile> &newServerFiles,
  const QList<MerginFile> &localFiles,
  const QString &projectDir,
  bool allowConfig,
  const SelectiveSyncConfig &config,
  const SelectiveSyncConfig &lastSyncConfig
)
{
  ProjectDiff diff;
  QHash<QString, MerginFile> oldServerFilesMap, newServerFilesMap;

  for ( MerginFile file : newServerFiles )
  {
    newServerFilesMap.insert( file.path, file );
  }
  for ( MerginFile file : oldServerFiles )
  {
    oldServerFilesMap.insert( file.path, file );
  }

  for ( MerginFile localFile : localFiles )
  {
    QString filePath = localFile.path;
    bool hasOldServer = oldServerFilesMap.contains( localFile.path );
    bool hasNewServer = newServerFilesMap.contains( localFile.path );
    QString chkOld = oldServerFilesMap.value( localFile.path ).checksum;
    QString chkNew = newServerFilesMap.value( localFile.path ).checksum;
    QString chkLocal = localFile.checksum;

    if ( !hasOldServer && !hasNewServer )
    {
      // L-A
      diff.localAdded << filePath;
    }
    else if ( hasOldServer && !hasNewServer )
    {
      if ( chkOld == chkLocal )
      {
        // R-D
        diff.remoteDeleted << filePath;
      }
      else
      {
        // C/R-D/L-U
        diff.conflictRemoteDeletedLocalUpdated << filePath;
      }
    }
    else if ( !hasOldServer && hasNewServer )
    {
      if ( chkNew != chkLocal )
      {
        // C/R-A/L-A
        diff.conflictRemoteAddedLocalAdded << filePath;
      }
      else
      {
        // R-A/L-A
        // TODO: need to do anything?
      }
    }
    else if ( hasOldServer && hasNewServer )
    {
      // file has already existed
      if ( chkOld == chkNew )
      {
        if ( chkNew != chkLocal )
        {
          // L-U
          if ( isFileDiffable( filePath ) )
          {
            // we need to do a diff here to figure out whether the file is actually changed or not
            // because the real content may be the same although the checksums do not match
            if ( GeodiffUtils::hasPendingChanges( projectDir, filePath ) )
              diff.localUpdated << filePath;
          }
          else
            diff.localUpdated << filePath;
        }
        else
        {
          // no change :-)
        }
      }
      else   // v1 != v2
      {
        if ( chkNew != chkLocal && chkOld != chkLocal )
        {
          // C/R-U/L-U
          if ( isFileDiffable( filePath ) )
          {
            // we need to do a diff here to figure out whether the file is actually changed or not
            // because the real content may be the same although the checksums do not match
            if ( GeodiffUtils::hasPendingChanges( projectDir, filePath ) )
              diff.conflictRemoteUpdatedLocalUpdated << filePath;
            else
              diff.remoteUpdated << filePath;
          }
          else
            diff.conflictRemoteUpdatedLocalUpdated << filePath;
        }
        else if ( chkNew != chkLocal )  // && old == local
        {
          // R-U
          diff.remoteUpdated << filePath;
        }
        else if ( chkOld != chkLocal )  // && new == local
        {
          // R-U/L-U
          // TODO: need to do anything?
        }
        else
          Q_ASSERT( false );   // impossible - should be handled already
      }
    }

    if ( hasOldServer )
      oldServerFilesMap.remove( filePath );
    if ( hasNewServer )
      newServerFilesMap.remove( filePath );
  }

  // go through files listed on the server, but not available locally
  for ( MerginFile file : newServerFilesMap )
  {
    bool hasOldServer = oldServerFilesMap.contains( file.path );

    if ( hasOldServer )
    {
      if ( oldServerFilesMap.value( file.path ).checksum == file.checksum )
      {
        // L-D
        if ( allowConfig )
        {
          bool shouldBeExcludedFromSync = excludeFromSync( file.path, config );
          if ( shouldBeExcludedFromSync )
          {
            continue;
          }

          // check if we should download missing files that were previously ignored (e.g. selective sync has been disabled)
          if ( config.downloadMissingFiles &&
               lastSyncConfig.isValid &&
               excludeFromSync( file.path, lastSyncConfig ) )
          {
            diff.remoteAdded << file.path;
            continue;
          }
        }
        diff.localDeleted << file.path;
      }
      else
      {
        // C/R-U/L-D
        diff.conflictRemoteUpdatedLocalDeleted << file.path;
      }
    }
    else
    {
      // R-A
      if ( allowConfig )
      {
        if ( MerginApi::excludeFromSync( file.path, config ) )
        {
          continue;
        }
      }
      diff.remoteAdded << file.path;
    }

    if ( hasOldServer )
      oldServerFilesMap.remove( file.path );
  }

  /*
  for ( MerginFile file : oldServerFilesMap )
  {
    // R-D/L-D
    // TODO: need to do anything?
  }
  */

  return diff;
}

MerginProject MerginApi::parseProjectMetadata( const QJsonObject &proj )
{
  MerginProject project;

  if ( proj.isEmpty() )
  {
    return project;
  }

  if ( proj.contains( QStringLiteral( "error" ) ) )
  {
    // handle project error (user might be logged out / do not have write rights / project is on different server / project is orphaned)
    project.remoteError = QString::number( proj.value( QStringLiteral( "error" ) ).toInt( 0 ) ); // error code
    return project;
  }

  project.projectName = proj.value( QStringLiteral( "name" ) ).toString();
  project.projectNamespace = proj.value( QStringLiteral( "namespace" ) ).toString();

  QString versionStr = proj.value( QStringLiteral( "version" ) ).toString();
  if ( versionStr.isEmpty() )
  {
    project.serverVersion = 0;
  }
  else if ( versionStr.startsWith( "v" ) ) // cut off 'v' part from v123
  {
    versionStr = versionStr.mid( 1 );
    project.serverVersion = versionStr.toInt();
  }

  QDateTime updated = QDateTime::fromString( proj.value( QStringLiteral( "updated" ) ).toString(), Qt::ISODateWithMs ).toUTC();
  if ( !updated.isValid() )
  {
    project.serverUpdated = QDateTime::fromString( proj.value( QStringLiteral( "created" ) ).toString(), Qt::ISODateWithMs ).toUTC();
  }
  else
  {
    project.serverUpdated = updated;
  }
  return project;
}


MerginProjectsList MerginApi::parseProjectsFromJson( const QJsonDocument &doc )
{
  if ( !doc.isObject() )
    return MerginProjectsList();

  QJsonObject object = doc.object();
  MerginProjectsList result;

  if ( object.contains( "projects" ) && object.value( "projects" ).isArray() ) // listProjects API
  {
    QJsonArray vArray = object.value( "projects" ).toArray();

    for ( auto it = vArray.constBegin(); it != vArray.constEnd(); ++it )
    {
      result << parseProjectMetadata( it->toObject() );
    }
  }
  else if ( !object.isEmpty() ) // listProjectsbyName API returns projects as separate objects not in array
  {
    for ( auto it = object.begin(); it != object.end(); ++it )
    {
      MerginProject project = parseProjectMetadata( it->toObject() );
      if ( !project.remoteError.isEmpty() )
      {
        // add project namespace/name from object name in case of error
        MerginApi::extractProjectName( it.key(), project.projectNamespace, project.projectName );
      }
      result << project;
    }
  }
  return result;
}

void MerginApi::refreshAuthToken()
{
  switch ( mUserAuth->authMethod() )
  {
    case MerginUserAuth::AuthMethod::SSO:
      // refresh tokens not implemented yet
      return;
    case MerginUserAuth::AuthMethod::Password:
      if ( !mUserAuth->hasAuthData() )
      {
        CoreUtils::log( QStringLiteral( "Auth" ), QStringLiteral( "Can not refresh token, missing credentials" ) );
        return;
      }

      if ( !mUserAuth->hasValidToken() )
      {
        CoreUtils::log( QStringLiteral( "Auth" ), QStringLiteral( "Token has expired or is empty, requesting new one" ) );
        authorize( mUserAuth->login(), mUserAuth->password() );
        mAuthLoopEvent.exec();
      }
  }
}

QStringList MerginApi::generateChunkIdsForSize( qint64 fileSize )
{
  qreal rawNoOfChunks = qreal( fileSize ) / UPLOAD_CHUNK_SIZE;
  int noOfChunks = qCeil( rawNoOfChunks );

  // edge case when file is empty, filesize equals zero
  // manually set one chunk so that file will be synced
  if ( fileSize <= 0 )
  {
    noOfChunks = 1;
  }

  QStringList chunks;
  for ( int i = 0; i < noOfChunks; i++ )
  {
    QString chunkID;

    if ( mPushVersion == MerginServerType::syncTransactionVersion::v2 )
    {
      chunkID = sTempChunkId;
    }
    else
    {
      chunkID = CoreUtils::uuidWithoutBraces( QUuid::createUuid() );
    }

    chunks.append( chunkID );
  }
  return chunks;
}

QJsonArray MerginApi::prepareUploadChangesJSON( const QList<MerginFile> &files )
{
  QJsonArray jsonArray;

  for ( const MerginFile &file : files )
  {
    QJsonObject fileObject;
    fileObject.insert( "path", file.path );

    fileObject.insert( "size", file.size );
    if ( !file.diffName.isEmpty() )
    {
      // doing diff-based upload
      QJsonObject diffObject;
      diffObject.insert( "path", file.diffName );
      diffObject.insert( "checksum", file.diffChecksum );
      diffObject.insert( "size", file.diffSize );

      fileObject.insert( "diff", diffObject );
      fileObject.insert( "checksum", file.diffBaseChecksum );
    }
    else
    {
      fileObject.insert( "checksum", file.checksum );
    }

    QJsonArray chunksJson;
    for ( const QString &id : file.chunks )
    {
      chunksJson.append( id );
    }
    fileObject.insert( "chunks", chunksJson );

    jsonArray.append( fileObject );
  }
  return jsonArray;
}

void MerginApi::finishTransaction( const QString &projectFullName, bool syncSuccessful )
{
  Q_ASSERT( mTransactionalStatus.contains( projectFullName ) );
  TransactionStatus &transaction = mTransactionalStatus[projectFullName];

  emit syncProjectStatusChanged( projectFullName, -1 );   // -1 means there's no sync going on

  if ( syncSuccessful )
  {
    // update the local metadata file
    writeData( transaction.projectMetadata, transaction.projectDir + "/" + MerginApi::sMetadataFile );

    if ( transaction.firstTimeDownload && transaction.ignoreSelectiveSync )
    {
      // store info that this project is ignoring selective sync
      if ( !CoreUtils::createEmptyFile( transaction.projectDir + "/" + sIgnoreSelectiveSyncFileFlag ) )
      {
        CoreUtils::log( "sync " + projectFullName, QStringLiteral( "Failed to create %1" ).arg( sIgnoreSelectiveSyncFileFlag ) );
        // not a big deal though, used only in tests
      }
    }

    // update info of local projects
    mLocalProjects.updateLocalVersion( transaction.projectDir, transaction.version );

    CoreUtils::log( "sync " + projectFullName, QStringLiteral( "### Finished ###  New project version: %1\n" ).arg( transaction.version ) );
  }
  else
  {
    CoreUtils::log( "sync " + projectFullName, QStringLiteral( "### FAILED ###\n" ) );
  }

  QString projectDir = transaction.projectDir;  // keep it before the transaction gets removed
  ProjectDiff diff = transaction.diff;
  int newVersion = syncSuccessful ? transaction.version : -1;

  if ( transaction.gpkgSchemaChanged || projectFileHasBeenUpdated( diff ) || authConfigurationHasChanged( diff ) )
  {
    emit projectReloadNeededAfterSync( projectFullName );
  }

  const bool versionUpToDate = mLocalProjects.projectFromMerginName( projectFullName ).localVersion == transaction.version; // Watch out, this is likely bug - always results to TRUE after sync
  const TransactionStatus::TransactionType transactionType = transaction.type;
  
  // role might have changed on the server even if there's nothing else to sync, so check it separately
  if ( !transaction.projectMetadata.isEmpty() )
  {
    QString serverRole = MerginProjectMetadata::fromJson( transaction.projectMetadata ).role;
    QString cachedRole = getCachedProjectRole( projectFullName );

    if ( !serverRole.isEmpty() && serverRole != cachedRole )
    {
      if ( updateCachedProjectRole( projectFullName, serverRole ) )
      {
        emit projectRoleUpdated( projectFullName, serverRole );
        CoreUtils::log( "sync " + projectFullName, QStringLiteral( "Project role updated to %1" ).arg( serverRole ) );
      }
    }
  }

  mTransactionalStatus.remove( projectFullName );

  // with no changes on server pull will report failed status however we want to continue with the sync loop
  if ( versionUpToDate && transactionType == TransactionStatus::TransactionType::Pull )
  {
    emit syncTransactionFinished( projectFullName, true, newVersion, TransactionStatus::TransactionType::Pull );
  }
  else
  {
    emit syncTransactionFinished( projectFullName, syncSuccessful, newVersion, transactionType );
  }
}

bool MerginApi::writeData( const QByteArray &data, const QString &path )
{
  QFile file( path );
  createPathIfNotExists( path );
  if ( !file.open( QIODevice::WriteOnly ) )
  {
    return false;
  }

  file.write( data );
  file.close();

  return true;
}

bool MerginApi::updateCachedProjectRole( const QString &projectFullName, const QString &newRole )
{
  LocalProject project = mLocalProjects.projectFromMerginName( projectFullName );
  if ( !project.isValid() )
  {
    return false;
  }

  QString metadataPath = project.projectDir + "/" + sMetadataFile;
  return CoreUtils::replaceValueInJson( metadataPath, "role", newRole );
}

void MerginApi::createPathIfNotExists( const QString &filePath )
{
  QDir dir;
  if ( !dir.exists( mDataDir ) )
    dir.mkpath( mDataDir );

  QFileInfo newFile( filePath );
  if ( !newFile.absoluteDir().exists() )
  {
    if ( !dir.mkpath( newFile.absolutePath() ) )
    {
      CoreUtils::log( "create path", QString( "Creating a folder failed for path: %1" ).arg( filePath ) );
    }
  }
}

bool MerginApi::isInIgnore( const QFileInfo &info )
{
  return sIgnoreExtensions.contains( info.suffix() ) || sIgnoreFiles.contains( info.fileName() ) || info.filePath().contains( sMetadataFolder + "/" );
}

bool MerginApi::excludeFromSync( const QString &filePath, const SelectiveSyncConfig &config )
{
  if ( config.isValid && config.enabled )
  {
    QFileInfo info( filePath );

    bool isExcludedFormat = sIgnoreImageExtensions.contains( info.suffix().toLower() );

    if ( !isExcludedFormat )
      return false;

    if ( config.dir.isEmpty() )
    {
      return true; // we are ignoring photos in the entire project
    }
    else if ( filePath.startsWith( config.dir ) )
    {
      return true; // we are ignoring photo in subfolder
    }
  }
  return false;
}

QSet<QString> MerginApi::listFiles( const QString &path )
{
  QSet<QString> files;
  QDirIterator it( path, QStringList() << QStringLiteral( "*" ), QDir::Files, QDirIterator::Subdirectories );
  while ( it.hasNext() )
  {
    it.next();
    if ( !isInIgnore( it.fileInfo() ) )
    {
      files << it.filePath().replace( path, "" );
    }
  }
  return files;
}

void MerginApi::deleteAccount()
{
  if ( !validateAuth() || mApiVersionStatus != MerginApiStatus::OK )
  {
    return;
  }

  QNetworkRequest request = getDefaultRequest();
  QUrl url( mApiRoot + QStringLiteral( "/v1/user" ) );
  request.setUrl( url );
  QNetworkReply *reply = mManager->deleteResource( request );
  connect( reply, &QNetworkReply::finished, this, [this]()
  {
    this->deleteAccountFinished();
  } );
  CoreUtils::log( "delete account " + mUserInfo->username(), QStringLiteral( "Requesting account deletion: " ) + url.toString() );
}

void MerginApi::deleteAccountFinished()
{
  QNetworkReply *r = qobject_cast<QNetworkReply *>( sender() );
  Q_ASSERT( r );

  if ( r->error() == QNetworkReply::NoError )
  {
    CoreUtils::log( "delete account " + mUserInfo->username(), QStringLiteral( "Success" ) );

    // remove all local projects from the device
    LocalProjectsList projects = mLocalProjects.projects();
    for ( const LocalProject &info : projects )
    {
      mLocalProjects.removeLocalProject( info.id() );
    }

    clearAuth();

    emit accountDeleted( true );
  }
  else
  {
    int statusCode = r->attribute( QNetworkRequest::HttpStatusCodeAttribute ).toInt();
    QString serverMsg = extractServerErrorMsg( r->readAll() );
    CoreUtils::log( "delete account " + mUserInfo->username(), QStringLiteral( "FAILED - %1 %2. %3" ).arg( statusCode ).arg( r->errorString() ).arg( serverMsg ) );
    if ( statusCode == 422 )
    {
      emit userIsAnOrgOwnerError();
    }
    else
    {
      emit networkErrorOccurred( serverMsg, QStringLiteral( "Mergin API error: deleteAccount" ) );
    }

    emit accountDeleted( false );
  }

  r->deleteLater();
}

void MerginApi::updateWorkspaceService( const QString &workspaceId, const QString &payload )
{
  if ( !validateAuth() || mApiVersionStatus != MerginApiStatus::OK )
  {
    return;
  }

  QNetworkRequest request = getDefaultRequest();
  const QUrl url( mApiRoot + QStringLiteral( "/v1/tests/workspaces/%1" ).arg( workspaceId ) );
  request.setUrl( url );
  request.setHeader( QNetworkRequest::ContentTypeHeader, "application/json" );

  const QJsonDocument doc = QJsonDocument::fromJson( payload.toUtf8() );
  const QByteArray data = doc.toJson();

  // Send PATCH request
  QNetworkReply *reply = mManager->sendCustomRequest( request, "PATCH", data );

  connect( reply, &QNetworkReply::finished, this, &MerginApi::updateWorkspaceStorageLimitFinished );

  CoreUtils::log( QStringLiteral( "update workspace storage limit" ),
                  QStringLiteral( "Updating workspace: %1" ).arg( url.toString() ) );
}

void MerginApi::updateWorkspaceStorageLimitFinished()
{
  QNetworkReply *r = qobject_cast<QNetworkReply *>( sender() );
  Q_ASSERT( r );

  if ( r->error() == QNetworkReply::NoError )
  {
    CoreUtils::log( QStringLiteral( "update workspace storage limit" ), QStringLiteral( "Successfully updated workspace limits" ) );

    emit workspaceLimitsUpdated();
  }
  else
  {
    CoreUtils::log( QStringLiteral( "update workspace storage limit" ),
                    QStringLiteral( "Error: %1" ).arg( r->errorString() ) );
  }

  r->deleteLater();
}

void MerginApi::getServerConfig()
{
  QNetworkRequest request = getDefaultRequest();
  QString urlString = mApiRoot + QStringLiteral( "/config" );
  QUrl url( urlString );
  request.setUrl( url );

  QNetworkReply *reply = mManager->get( request );

  connect( reply, &QNetworkReply::finished, this, &MerginApi::getServerConfigReplyFinished );
  CoreUtils::log( "Config", QStringLiteral( "Requesting server configuration: " ) + url.toString() );
}

void MerginApi::getServerConfigReplyFinished()
{
  QNetworkReply *r = qobject_cast<QNetworkReply *>( sender() );
  Q_ASSERT( r );

  // api root might have changed while the request was running, ignore the outdated reply
  if ( !r->request().url().toString().startsWith( mApiRoot ) )
  {
    CoreUtils::log( "Config", QStringLiteral( "Ignoring reply from outdated server: " ) + r->request().url().toString() );
    r->deleteLater();
    return;
  }

  if ( r->error() == QNetworkReply::NoError )
  {
    CoreUtils::log( "Config", QStringLiteral( "Success" ) );
    const QJsonDocument doc = QJsonDocument::fromJson( r->readAll() );
    if ( doc.isObject() )
    {
      const QString serverType = doc.object().value( QStringLiteral( "server_type" ) ).toString();
      const QString apiVersion = doc.object().value( QStringLiteral( "version" ) ).toString();
      const QString diagnosticUrl = doc.object().value( QStringLiteral( "diagnostic_logs_url" ) ).toString();
      int major = -1;
      int minor = -1;

      const bool validVersion = parseVersion( apiVersion, major, minor );

      if ( !validVersion )
      {
        CoreUtils::log( QStringLiteral( "Server version" ), QStringLiteral( "Cannot parse server version" ) );
      }
      else
      {
        setApiVersion( apiVersion );
      }

      if ( serverType == QStringLiteral( "ee" ) )
      {
        setServerType( MerginServerType::EE );
        if ( validVersion )
        {
          CoreUtils::log( QStringLiteral( "Server version" ), QStringLiteral( "%1.%2 EE" ).arg( major ).arg( minor ) );
        }
      }
      else if ( serverType == QStringLiteral( "ce" ) )
      {
        setServerType( MerginServerType::CE );
        if ( validVersion )
        {
          CoreUtils::log( QStringLiteral( "Server version" ), QStringLiteral( "%1.%2 CE" ).arg( major ).arg( minor ) );
        }
      }
      else if ( serverType == QStringLiteral( "saas" ) )
      {
        setServerType( MerginServerType::SAAS );
        if ( validVersion )
        {
          CoreUtils::log( QStringLiteral( "Server version" ), QStringLiteral( "%1.%2 SAAS" ).arg( major ).arg( minor ) );
        }
      }

      if ( serverVersionIsAtLeast( 2025, 4, 0 ) && diagnosticUrl.isEmpty() )
      {
        mServerDiagnosticLogsUrl = mApiRoot + QStringLiteral( "/v2/diagnostic-logs" );
      }
      else if ( !diagnosticUrl.isEmpty() )
      {
        mServerDiagnosticLogsUrl = diagnosticUrl;
      }
      else
      {
        mServerDiagnosticLogsUrl = MerginApi::sDefaultReportLogUrl;
      }

      // will be dropped support for old servers (mostly CE servers without workspaces)
      if ( !serverVersionIsAtLeast( MINIMUM_SERVER_VERSION_MAJOR, MINIMUM_SERVER_VERSION_MINOR + 1, 0 ) )
      {
        emit migrationRequested( QString( "%1.%2" ).arg( major ).arg( minor ) );
      }

      const bool ssoEnabled = doc.object().value( QStringLiteral( "sso_enabled" ) ).toBool( false );
      setApiSupportsSso( ssoEnabled );

      const bool userSelfRegistrationEnabled = doc.object().value( QStringLiteral( "user_self_registration" ) ).toBool( false );
      setUserSelfRegistrationEnabled( userSelfRegistrationEnabled );

      const bool pullV2Enabled = doc.object().value( QStringLiteral( "v2_pull_enabled" ) ).toBool( false );
      const bool pushV2Enabled = doc.object().value( QStringLiteral( "v2_push_enabled" ) ).toBool( false );
      if ( pullV2Enabled )
      {
        mPullVersion = MerginServerType::syncTransactionVersion::v2;
      }
      if ( pushV2Enabled )
      {
        mPushVersion = MerginServerType::syncTransactionVersion::v2;
      }
    }
  }
  else
  {
    int statusCode = r->attribute( QNetworkRequest::HttpStatusCodeAttribute ).toInt();
    if ( statusCode == 404 ) // legacy (old) server
    {
      setServerType( MerginServerType::OLD );
      emit migrationRequested( "legacy" );
    }
    else
    {
      QString serverMsg = extractServerErrorMsg( r->readAll() );
      QString message = QStringLiteral( "Network API error: %1(): %2. %3" ).arg( QStringLiteral( "getServerType" ), r->errorString(), serverMsg );
      emit networkErrorOccurred( serverMsg, QStringLiteral( "Mergin API error: getServerType" ) );
      CoreUtils::log( "server type", QStringLiteral( "FAILED - %1" ).arg( message ) );
    }
  }

  r->deleteLater();
}

MerginServerType::ServerType MerginApi::serverType() const
{
  return mServerType;
}

QString MerginApi::serverDiagnosticLogsUrl() const
{
  return mServerDiagnosticLogsUrl;
}


void MerginApi::setServerType( const MerginServerType::ServerType &serverType )
{
  if ( mServerType != serverType )
  {
    if ( mServerType == MerginServerType::OLD && serverType == MerginServerType::SAAS )
    {
      emit serverWasUpgraded();
    }

    mServerType = serverType;
    QSettings settings;
    settings.beginGroup( QStringLiteral( "Input/" ) );
    settings.setValue( QStringLiteral( "serverType" ), mServerType );
    settings.endGroup();
    emit serverTypeChanged();
    emit apiSupportsWorkspacesChanged();
  }
}

void MerginApi::listWorkspaces()
{
  if ( !validateAuth() || mApiVersionStatus != MerginApiStatus::OK )
  {
    emit listWorkspacesFailed();
    return;
  }

  QUrl url( mApiRoot + QStringLiteral( "/v1/workspaces" ) );
  QNetworkRequest request = getDefaultRequest( mUserAuth->hasAuthData() );
  request.setUrl( url );

  QNetworkReply *reply = mManager->get( request );
  CoreUtils::log( "list workspaces", QStringLiteral( "Requesting: " ) + url.toString() );
  connect( reply, &QNetworkReply::finished, this, &MerginApi::listWorkspacesReplyFinished );
}

void MerginApi::listWorkspacesReplyFinished()
{
  QNetworkReply *r = qobject_cast<QNetworkReply *>( sender() );
  Q_ASSERT( r );

  if ( r->error() == QNetworkReply::NoError )
  {
    CoreUtils::log( "list workspaces", QStringLiteral( "Success" ) );
    QJsonDocument doc = QJsonDocument::fromJson( r->readAll() );
    if ( doc.isArray() )
    {
      QMap<int, QString> workspaces;
      QJsonArray array = doc.array();
      for ( auto it = array.constBegin(); it != array.constEnd(); ++it )
      {
        QJsonObject ws = it->toObject();
        workspaces.insert( ws.value( QStringLiteral( "id" ) ).toInt(), ws.value( QStringLiteral( "name" ) ).toString() );
      }

      mUserInfo->updateWorkspacesList( workspaces );

      emit listWorkspacesFinished( workspaces );
    }
    else
    {
      emit listWorkspacesFailed();
    }
  }
  else
  {
    QString serverMsg = extractServerErrorMsg( r->readAll() );
    QString message = QStringLiteral( "Network API error: %1(): %2. %3" ).arg( QStringLiteral( "listWorkspaces" ), r->errorString(), serverMsg );
    CoreUtils::log( "list workspaces", QStringLiteral( "FAILED - %1" ).arg( message ) );
    emit networkErrorOccurred( serverMsg, QStringLiteral( "Mergin API error: listWorkspaces" ) );
    emit listWorkspacesFailed();
  }

  r->deleteLater();
}

void MerginApi::listInvitations()
{
  if ( !validateAuth() || mApiVersionStatus != MerginApiStatus::OK )
  {
    emit listInvitationsFailed();
    return;
  }

  QUrl url( mApiRoot + QStringLiteral( "/v1/workspace/invitations" ) );
  QNetworkRequest request = getDefaultRequest( mUserAuth->hasAuthData() );
  request.setUrl( url );

  QNetworkReply *reply = mManager->get( request );
  CoreUtils::log( "list invitations", QStringLiteral( "Requesting: " ) + url.toString() );
  connect( reply, &QNetworkReply::finished, this, &MerginApi::listInvitationsReplyFinished );
}

void MerginApi::listInvitationsReplyFinished()
{
  QNetworkReply *r = qobject_cast<QNetworkReply *>( sender() );
  Q_ASSERT( r );

  if ( r->error() == QNetworkReply::NoError )
  {
    CoreUtils::log( "list invitations", QStringLiteral( "Success" ) );
    QJsonDocument doc = QJsonDocument::fromJson( r->readAll() );
    if ( doc.isArray() )
    {
      QList<MerginInvitation> invitations;
      QJsonArray array = doc.array();
      for ( auto it = array.constBegin(); it != array.constEnd(); ++it )
      {
        MerginInvitation invite = MerginInvitation::fromJsonObject( it->toObject() );
        invitations.append( invite );
      }

      emit listInvitationsFinished( invitations );
    }
    else
    {
      emit listInvitationsFailed();
    }
  }
  else
  {
    QString serverMsg = extractServerErrorMsg( r->readAll() );
    QString message = QStringLiteral( "Network API error: %1(): %2. %3" ).arg( QStringLiteral( "listInvitations" ), r->errorString(), serverMsg );
    CoreUtils::log( "list invitations", QStringLiteral( "FAILED - %1" ).arg( message ) );
    emit networkErrorOccurred( serverMsg, QStringLiteral( "Mergin API error: listInvitations" ) );
    emit listInvitationsFailed();
  }

  r->deleteLater();
}

void MerginApi::processInvitation( const QString &uuid, bool accept )
{
  if ( !validateAuth() || mApiVersionStatus != MerginApiStatus::OK )
  {
    emit processInvitationFailed();
    return;
  }

  QNetworkRequest request = getDefaultRequest( true );
  QString urlString = mApiRoot + QStringLiteral( "/v1/workspace/invitation/%1" ).arg( uuid );
  QUrl url( urlString );
  request.setUrl( url );
  request.setRawHeader( "Content-Type", "application/json" );
  request.setAttribute( static_cast<QNetworkRequest::Attribute>( AttrAcceptFlag ), accept );

  QJsonDocument jsonDoc;
  QJsonObject jsonObject;
  jsonObject.insert( QStringLiteral( "accept" ), accept );
  jsonDoc.setObject( jsonObject );
  QByteArray json = jsonDoc.toJson( QJsonDocument::Compact );
  QNetworkReply *reply = mManager->post( request, json );
  CoreUtils::log( "process invitation", QStringLiteral( "Requesting: " ) + url.toString() );
  connect( reply, &QNetworkReply::finished, this, &MerginApi::processInvitationReplyFinished );
}

void MerginApi::processInvitationReplyFinished()
{
  QNetworkReply *r = qobject_cast<QNetworkReply *>( sender() );
  Q_ASSERT( r );

  const bool accept = r->request().attribute( static_cast<QNetworkRequest::Attribute>( AttrAcceptFlag ) ).toBool();

  if ( r->error() == QNetworkReply::NoError )
  {
    CoreUtils::log( "process invitation", QStringLiteral( "Success" ) );

    // if server version is at least 2025.4.1, let's get workspaceId from response and switch to it
    // emit processInvitationSuccess to navigate to project's page in qml
    if ( serverVersionIsAtLeast( 2025, 4, 1 ) && accept )
    {
      const QByteArray data = r->readAll();
      const QJsonDocument doc = QJsonDocument::fromJson( data );

      if ( doc.isObject() )
      {
        const QJsonObject responseObj = doc.object();
        const MerginInvitation invitation = MerginInvitation::fromJsonObject( responseObj );
        QMap<int, QString> workspaces = mUserInfo->workspaces();
        workspaces.insert( invitation.workspaceId, invitation.workspace );
        mUserInfo->updateWorkspacesList( workspaces );
        mUserInfo->setActiveWorkspace( invitation.workspaceId );
        emit processInvitationSuccess();
      }
    }
  }
  else
  {
    const QString serverMsg = extractServerErrorMsg( r->readAll() );
    const QString message = QStringLiteral( "Network API error: %1(): %2. %3" ).arg( QStringLiteral( "processInvitation" ), r->errorString(), serverMsg );
    CoreUtils::log( "process invitation", QStringLiteral( "FAILED - %1" ).arg( message ) );
    emit networkErrorOccurred( serverMsg, QStringLiteral( "Mergin API error: processInvitation" ) );
    emit processInvitationFailed();
  }

  emit processInvitationFinished( accept );

  r->deleteLater();
}

bool MerginApi::createWorkspace( const QString &workspaceName )
{
  if ( !validateAuth() )
  {
    emit missingAuthorizationError( workspaceName );
    return false;
  }

  if ( mApiVersionStatus != MerginApiStatus::OK )
  {
    return false;
  }

  if ( !CoreUtils::isValidName( workspaceName ) )
  {
    emit notifyError( tr( "Workspace name contains invalid characters" ) );
    return false;
  }

  QNetworkRequest request = getDefaultRequest();
  QUrl url( mApiRoot + QString( "/v1/workspace" ) );
  request.setUrl( url );
  request.setRawHeader( "Content-Type", "application/json" );
  request.setRawHeader( "Accept", "application/json" );
  request.setAttribute( static_cast<QNetworkRequest::Attribute>( AttrWorkspaceName ), workspaceName );

  QJsonDocument jsonDoc;
  QJsonObject jsonObject;
  jsonObject.insert( QStringLiteral( "name" ), workspaceName );
  jsonDoc.setObject( jsonObject );
  QByteArray json = jsonDoc.toJson( QJsonDocument::Compact );

  QNetworkReply *reply = mManager->post( request, json );
  connect( reply, &QNetworkReply::finished, this, &MerginApi::createWorkspaceReplyFinished );
  CoreUtils::log( "create " + workspaceName, QStringLiteral( "Requesting workspace creation: " ) + url.toString() );

  return true;
}

void MerginApi::signOut()
{
  CoreUtils::log( QStringLiteral( "Auth" ), QStringLiteral( "User about to sign out" ) );
  clearAuth();
}

void MerginApi::refreshUserData()
{
  getUserInfo();

  if ( apiSupportsWorkspaces() )
  {
    getWorkspaceInfo();
    // getServiceInfo is called automatically when workspace info finishes
  }
  else if ( mServerType == MerginServerType::OLD )
  {
    getServiceInfo();
  }
}

void MerginApi::createWorkspaceReplyFinished()
{
  QNetworkReply *r = qobject_cast<QNetworkReply *>( sender() );
  Q_ASSERT( r );

  QString workspaceName = r->request().attribute( static_cast<QNetworkRequest::Attribute>( AttrWorkspaceName ) ).toString();

  if ( r->error() == QNetworkReply::NoError )
  {
    CoreUtils::log( "create " + workspaceName, QStringLiteral( "Success" ) );
    emit workspaceCreated( workspaceName );
  }
  else
  {
    const QByteArray data = r->readAll();
    QString serverMsg = extractServerErrorMsg( data );
    QString message = QStringLiteral( "FAILED - %1: %2" ).arg( r->errorString(), serverMsg );
    CoreUtils::log( "create " + workspaceName, message );

    const int httpCode = r->attribute( QNetworkRequest::HttpStatusCodeAttribute ).toInt();
    const QString serverErrorCode = extractServerErrorCode( data );

    if ( httpCode == 409 )
    {
      emit networkErrorOccurred( tr( "Workspace %1 already exists" ).arg( workspaceName ), QStringLiteral( "Mergin API error: createWorkspace" ), httpCode, workspaceName, serverErrorCode );
    }
    else
    {
      emit networkErrorOccurred( serverMsg, QStringLiteral( "Mergin API error: createWorkspace" ), httpCode, workspaceName, serverErrorCode );
    }
  }
  r->deleteLater();
}

bool MerginApi::apiSupportsWorkspaces()
{
  if ( mServerType == MerginServerType::SAAS || mServerType == MerginServerType::EE )
  {
    return true;
  }
  else
  {
    return false;
  }
}

DownloadQueueItem::DownloadQueueItem( const QString &fp, qint64 s, int v, qint64 rf, qint64 rt, bool diff )
  : filePath( fp ), size( s ), version( v ), rangeFrom( rf ), rangeTo( rt ), downloadDiff( diff )
{
  tempFileName = CoreUtils::uuidWithoutBraces( QUuid::createUuid() );
}

void MerginApi::reloadProjectRole( const QString &projectFullName )
{
  if ( projectFullName.isEmpty() )
    return;

  QNetworkReply *reply = getProjectInfo( projectFullName, mUserAuth->hasAuthData() );
  if ( !reply )
    return;

  CoreUtils::log( QStringLiteral( "Project metadata" ), QStringLiteral( "Requesting metadata update for project - %1" ).arg( projectFullName ) );

  reply->request().setAttribute( static_cast<QNetworkRequest::Attribute>( AttrProjectFullName ), projectFullName );
  connect( reply, &QNetworkReply::finished, this, &MerginApi::reloadProjectRoleReplyFinished );
}

void MerginApi::reloadProjectRoleReplyFinished()
{
  QNetworkReply *r = qobject_cast<QNetworkReply *>( sender() );
  Q_ASSERT( r );

  QString projectFullName = r->request().attribute( static_cast<QNetworkRequest::Attribute>( AttrProjectFullName ) ).toString();
  QString cachedRole = MerginApi::getCachedProjectRole( projectFullName );

  if ( r->error() == QNetworkReply::NoError )
  {
    QByteArray data = r->readAll();
    MerginProjectMetadata serverProject = MerginProjectMetadata::fromJson( data );
    QString role = serverProject.role;

    CoreUtils::log( QStringLiteral( "Project metadata" ), QStringLiteral( "Success, project role %1, cached role %2" ).arg( role, cachedRole ) );

    if ( role != cachedRole )
    {
      if ( updateCachedProjectRole( projectFullName, role ) )
      {
        emit projectRoleUpdated( projectFullName, role );
        CoreUtils::log( QStringLiteral( "Project metadata" ), QStringLiteral( "Project role updated to %1" ).arg( role ) );
      }
    }
  }
  else
  {
    CoreUtils::log( QStringLiteral( "Project metadata" ), QStringLiteral( "Request failed, the project is not available, you are offline or missing auth" ) );
  }

  r->deleteLater();
}

QString MerginApi::getCachedProjectRole( const QString &projectFullName ) const
{
  if ( projectFullName.isEmpty() )
    return QString();

  QString projectDir = mLocalProjects.projectFromMerginName( projectFullName ).projectDir;

  if ( projectDir.isEmpty() )
    return QString();

  MerginProjectMetadata cachedProjectMetadata = MerginProjectMetadata::fromCachedJson( projectDir + "/" + sMetadataFile );

  return cachedProjectMetadata.role;
}

void MerginApi::startSsoFlow( const QString &clientId )
{
  CoreUtils::log( "SSO", QStringLiteral( "Starting SSO flow for clientId: %1" ).arg( clientId ) );
  mOauth2Flow.setAuthorizationUrl( QUrl( mApiRoot + QStringLiteral( "/v2/sso/authorize" ) ) );
  // TODO Qt 6.9: use setTokenUrl() in the abstract parent class instead.
  mOauth2Flow.setAccessTokenUrl( QUrl( mApiRoot + QStringLiteral( "/v2/sso/token" ) ) );
  mOauth2Flow.setClientIdentifier( clientId );
  mOauth2Flow.setScope( QString() );

  if ( !mOauth2ReplyHandler )
  {
#ifdef MOBILE_OS
    mOauth2ReplyHandler = new QOAuthUriSchemeReplyHandler( CALLBACK_URL, &mOauth2Flow );
#else
    mOauth2ReplyHandler = new QOAuthHttpServerReplyHandler( OAUTH2_LISTEN_ADDRESS, OAUTH2_LISTEN_PORT, &mOauth2Flow );
    const QString msg = tr( "You can now close this page and return to Mergin Maps" );
    mOauth2ReplyHandler->setCallbackText( msg );
#endif

    mOauth2Flow.setReplyHandler( mOauth2ReplyHandler );

    connect( &mOauth2Flow, &QAbstractOAuth::authorizeWithBrowser, this, [this]( const QUrl & url )
    {
      CoreUtils::log( "SSO", QStringLiteral( "Opening browser to authorize: %1" ).arg( url.toString() ) );
      QDesktopServices::openUrl( url );
    } );

    connect( &mOauth2Flow, &QAbstractOAuth::granted, this, [this]
    {
      CoreUtils::log( "SSO", QStringLiteral( "Successfully authorized, token expires at: %1" ).arg( mOauth2Flow.expirationAt().toString() ) );
      mUserAuth->setFromSso( mOauth2Flow.token(), mOauth2Flow.expirationAt() );
      mOauth2ReplyHandler->close();
      getUserInfo();
    } );

    connect( &mOauth2Flow, &QAbstractOAuth2::error, this, [this]( const QString & error, const QString & errorDescription, const QUrl & uri )
    {
      Q_UNUSED( uri )
      CoreUtils::log( "SSO", QStringLiteral( "OAuth2 error %1: %2" ).arg( error, errorDescription ) );
      mOauth2ReplyHandler->close();
      emit authFailed();
      emit notifyError( tr( "SSO authorization failed" ) );
    } );
  }

  if ( !mOauth2ReplyHandler->isListening() )
  {
#ifdef MOBILE_OS
    mOauth2ReplyHandler->listen();
#else
    mOauth2ReplyHandler->listen( OAUTH2_LISTEN_ADDRESS, OAUTH2_LISTEN_PORT );
#endif
  }

  if ( mOauth2ReplyHandler->isListening() )
  {
    // Initiate the authorization
#ifdef MOBILE_OS
    CoreUtils::log( "SSO", QStringLiteral( "Listening for callback" ) );
#else
    CoreUtils::log( "SSO", QStringLiteral( "Listening for callback on port: %1" ).arg( mOauth2ReplyHandler->port() ) );
#endif
    mOauth2Flow.grant();
  }
  else
  {
    CoreUtils::log( "SSO", QStringLiteral( "Could not start listening for callback" ) );
    emit authFailed();
    emit notifyError( tr( "SSO authorization failed" ) );
  }
}

void MerginApi::abortSsoFlow()
{
  CoreUtils::log( "SSO", QStringLiteral( "SSO flow aborted" ) );
  if ( mOauth2ReplyHandler && mOauth2ReplyHandler->isListening() )
    mOauth2ReplyHandler->close();
}

bool MerginApi::isRetryableNetworkError( QNetworkReply *reply )
{
  Q_ASSERT( reply );

  QNetworkReply::NetworkError err = reply->error();

  bool isRetryableError = ( err == QNetworkReply::TimeoutError ||
                            err == QNetworkReply::TemporaryNetworkFailureError ||
                            err == QNetworkReply::NetworkSessionFailedError ||
                            err == QNetworkReply::UnknownNetworkError ||
                            err == QNetworkReply::RemoteHostClosedError ||
                            err == QNetworkReply::ProxyConnectionClosedError ||
                            err == QNetworkReply::ProxyTimeoutError ||
                            err == QNetworkReply::UnknownProxyError ||
                            err == QNetworkReply::ServiceUnavailableError );

  return isRetryableError;
}

void MerginApi::setNetworkManager( QNetworkAccessManager *manager )
{
  if ( !manager )
    return;

  if ( mManager == manager )
    return;

  mManager = manager;

  emit networkManagerChanged();
}

bool MerginApi::apiSupportsSso() const
{
  return mApiSupportsSso;
}

void MerginApi::setApiSupportsSso( const bool ssoSupported )
{
  if ( mApiSupportsSso == ssoSupported )
    return;

  mApiSupportsSso = ssoSupported;
  emit apiSupportsSsoChanged();
}

bool MerginApi::userSelfRegistrationEnabled() const
{
  return mUserSelfRegistrationEnabled;
}

void MerginApi::setUserSelfRegistrationEnabled( bool userSelfRegistrationEnabled )
{
  if ( mUserSelfRegistrationEnabled == userSelfRegistrationEnabled )
    return;

  mUserSelfRegistrationEnabled = userSelfRegistrationEnabled;
  emit userSelfRegistrationEnabledChanged();
}

QString MerginApi::apiVersion() const
{
  return mApiVersion;
}

void MerginApi::setApiVersion( const QString &apiVersion )
{
  if ( mApiVersion != apiVersion )
  {
    mApiVersion = apiVersion;
  }
}

bool MerginApi::serverVersionIsAtLeast( const int requiredMajor, const int requiredMinor, const int requiredPatch ) const
{
  int serverMajor = -1;
  int serverMinor = -1;
  int serverPatch = -1;
  const bool validVersion = parseVersion( mApiVersion, serverMajor, serverMinor, serverPatch );

  if ( !validVersion )
    return false;

  // check major
  if ( serverMajor > requiredMajor )
    return true;
  if ( serverMajor < requiredMajor )
    return false;

  // check minor
  if ( serverMinor > requiredMinor )
    return true;
  if ( serverMinor < requiredMinor )
    return false;

  // check patch
  return serverPatch >= requiredPatch;
}
