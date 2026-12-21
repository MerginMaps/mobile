/***************************************************************************
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 2 of the License, or     *
 *   (at your option) any later version.                                   *
 *                                                                         *
 ***************************************************************************/

#include "geodiffutils.h"

#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryFile>
#include <QUuid>

#include <filesystem>

#include <geodiff.h>
#include "coreutils.h"

/**
 * Singleton pattern - to create context
 */
class GeodiffContext
{

  public:
    GeodiffContext( GeodiffContext const & )  = delete;
    void operator=( GeodiffContext const & )  = delete;
    static GeodiffContext &instance();

    GEODIFF_ContextH handle() const;
  private:
    GeodiffContext()
    {
      mHandle = GEODIFF_createContext();
      GEODIFF_CX_setLoggerCallback( mHandle, &GeodiffUtils::log );
      GEODIFF_CX_setMaximumLoggerLevel( mHandle, GEODIFF_LoggerLevel::LevelDebug );
    }
    ~GeodiffContext()
    {
      if ( mHandle )
      {
        GEODIFF_CX_destroy( mHandle );
        mHandle = nullptr;
      }
    }

    GEODIFF_ContextH mHandle = nullptr;
};

GeodiffContext &GeodiffContext::instance()
{
  static GeodiffContext instance;
  return instance;
}

GEODIFF_ContextH GeodiffContext::handle() const
{
  return mHandle;
}

void GeodiffUtils::init()
{
  Q_UNUSED( GeodiffContext::instance() );
}

QString GeodiffUtils::diffableFilePendingChanges( const QString &projectDir, const QString &filePath, bool onlySummary )
{
  QString diffName;
  int res = createChangeset( projectDir, filePath, diffName );
  QString diffPath = projectDir + "/.mergin/" + diffName;
  QString basePath = projectDir + "/.mergin/" + filePath;

  if ( res == GEODIFF_SUCCESS )
  {
    QTemporaryFile f;
    if ( !f.open() )
      return "ERROR";
    QString jsonPath = f.fileName();
    f.close();

    int resList = onlySummary ? GEODIFF_listChangesSummary( GeodiffContext::instance().handle(), diffPath.toUtf8(), jsonPath.toUtf8() ) : GEODIFF_listChanges( GeodiffContext::instance().handle(), diffPath.toUtf8(), jsonPath.toUtf8() );

    QFile::remove( diffPath );  // we don't need the temporary diff file anymore

    if ( resList == GEODIFF_SUCCESS )
    {
      QFile fJson( jsonPath );
      if ( !fJson.open( QIODevice::ReadOnly ) )
      {
        QFile::remove( jsonPath );
        return "ERROR";
      }
      QString json = QString::fromUtf8( fJson.readAll() );
      fJson.close();
      QFile::remove( jsonPath );  // we don't need the temporary json file anymore
      return json;
    }
  }

  return "ERROR";
}


int GeodiffUtils::createChangeset( const QString &projectDir, const QString &fileName, QString &diffName )
{
  QString uuid = CoreUtils::uuidWithoutBraces( QUuid::createUuid() );
  diffName = fileName + "-diff-" + uuid;
  QString modifiedAbsPath = projectDir + "/" + fileName;
  QString baseAbsPath = projectDir + "/.mergin/" + fileName;
  QString diffAbsPath = projectDir + "/.mergin/" + diffName;
  return GEODIFF_createChangeset( GeodiffContext::instance().handle(), baseAbsPath.toUtf8(), modifiedAbsPath.toUtf8(), diffAbsPath.toUtf8() );
}

bool GeodiffUtils::hasPendingChanges( const QString &projectDir, const QString &filePath )
{
  QString summaryJson = diffableFilePendingChanges( projectDir, filePath, true );
  if ( summaryJson.startsWith( "ERROR" ) )
    return true;  // something went wrong - let's assume the file has changed

  return !GeodiffUtils::parseChangesetSummary( summaryJson ).isEmpty();
}

GeodiffUtils::ChangesetSummary GeodiffUtils::parseChangesetSummary( const QString &json )
{
  ChangesetSummary summary;
  QJsonDocument doc = QJsonDocument::fromJson( json.toUtf8() );
  const QJsonArray lst = doc.object()["geodiff_summary"].toArray();
  for ( const auto &item : lst )
  {
    QJsonObject itemObj = item.toObject();
    QString tableName = itemObj["table"].toString();
    TableSummary tableSummary;
    tableSummary.inserts = itemObj["insert"].toInt();
    tableSummary.updates = itemObj["update"].toInt();
    tableSummary.deletes = itemObj["delete"].toInt();
    summary[tableName] = tableSummary;
  }
  return summary;
}


bool GeodiffUtils::applyDiffs( const QString &src, const QStringList &diffFiles )
{
  if ( diffFiles.isEmpty() )
  {
    CoreUtils::log( "GEODIFF", "assemble server file fail: no input diff files!" );
    return false;
  }

  for ( QString diffFile : diffFiles )
  {
    int res = GEODIFF_applyChangeset( GeodiffContext::instance().handle(), src.toUtf8().constData(), diffFile.toUtf8().constData() );
    if ( res != GEODIFF_SUCCESS )
    {
      CoreUtils::log( "GEODIFF", "assemble server file fail: apply changeset failed " + diffFile );
      return false;
    }
  }
  return true;
}

bool GeodiffUtils::applyChangeset( const QString &src, const QString &changeset )
{
  int res = GEODIFF_applyChangeset( GeodiffContext::instance().handle(), src.toUtf8(), changeset.toUtf8() );
  return ( res == GEODIFF_SUCCESS );
}

bool GeodiffUtils::rebase( const QString &base, const QString &modified_their, const QString &modified, const QString &conflictfile )
{
  int res = GEODIFF_rebase( GeodiffContext::instance().handle(),
                            base.toUtf8().constData(),
                            modified_their.toUtf8().constData(),
                            modified.toUtf8().constData(),
                            conflictfile.toUtf8().constData()
                          );
  return ( res == GEODIFF_SUCCESS );
}

void GeodiffUtils::log( GEODIFF_LoggerLevel level, const char *msg )
{
  QString prefix;
  switch ( level )
  {
    case LevelError: prefix = "GEODIFF error"; break;
    case LevelWarning: prefix = "GEODIFF warning"; break;
    case LevelInfo: prefix = "GEODIFF info"; break;
    case LevelDebug: prefix = "GEODIFF debug"; break;
    default: break;
  }
  CoreUtils::log( prefix, msg );
}

/**
 * SQLite's backup copies page 1 of the source as is, so a copy of a database in WAL mode keeps the WAL marker
 * (header bytes 18-19 == 2) although the copy itself was written in rollback mode. Mark it back as rollback mode,
 * the same way "PRAGMA journal_mode = DELETE" does, so it can be opened without creating -wal/-shm files
 * (e.g. in read-only locations) and is uploaded just like any other gpkg.
 * Only safe on a file nobody has open and without -wal content, which holds for a freshly made copy.
 *
 * This should be removed once GEODIFF_makeCopySqlite is updated to leave the gpkg in rollback mode.
 */
static void clearWalMarker( const QString &path )
{
  if ( QFile::exists( path + QStringLiteral( "-wal" ) ) || QFile::exists( path + QStringLiteral( "-shm" ) ) )
    return;

  QFile f( path );
  if ( !f.open( QIODevice::ReadWrite ) )
  {
    CoreUtils::log( QStringLiteral( "WAL" ), QStringLiteral( "Failed to open %1 to clear the WAL marker" ).arg( path ) );
    return;
  }

  const QByteArray header = f.read( 20 );
  const QByteArray magic( "SQLite format 3\0", 16 );
  if ( header.size() != 20 || !header.startsWith( magic ) || header.at( 18 ) != 2 || header.at( 19 ) != 2 )
    return;  // not a sqlite database marked as WAL - leave it untouched

  if ( !f.seek( 18 ) || f.write( QByteArray( 2, 1 ) ) != 2 )
    CoreUtils::log( QStringLiteral( "WAL" ), QStringLiteral( "Failed to clear the WAL marker of %1" ).arg( path ) );
}

bool GeodiffUtils::copyWalAware( const QString &src, const QString &dst )
{
  if ( src.endsWith( QLatin1String( ".gpkg" ), Qt::CaseInsensitive ) )
  {
    const int res = GEODIFF_makeCopySqlite( GeodiffContext::instance().handle(), src.toUtf8().constData(), dst.toUtf8().constData() );
    if ( res != GEODIFF_SUCCESS )
      return false;

    clearWalMarker( dst );
    return true;
  }
  else
  {
    return QFile::copy( src, dst );
  }
}

static bool removeWalFiles( const QString &path )
{
  if ( !path.endsWith( QLatin1String( ".gpkg" ), Qt::CaseInsensitive ) )
    return true;

  for ( const QString &suffix : { QStringLiteral( "-wal" ), QStringLiteral( "-shm" ) } )
  {
    const QString sidecar = path + suffix;
    if ( QFile::exists( sidecar ) && !QFile::remove( sidecar ) )
    {
      CoreUtils::log( QStringLiteral( "WAL" ), QStringLiteral( "Failed to remove %1" ).arg( sidecar ) );
      return false;
    }
  }
  return true;
}

bool GeodiffUtils::removeWalAware( const QString &path )
{
  if ( !removeWalFiles( path ) )
    return false;

  return QFile::remove( path );
}

bool GeodiffUtils::replaceWalAware( const QString &src, const QString &dst )
{
  if ( !removeWalFiles( dst ) )
    return false;

  // unlike QFile::rename, std::filesystem::rename replaces an existing destination
  std::error_code ec;
  std::filesystem::rename( QFileInfo( src ).filesystemAbsoluteFilePath(), QFileInfo( dst ).filesystemAbsoluteFilePath(), ec );
  if ( ec )
  {
    CoreUtils::log( QStringLiteral( "WAL" ), QStringLiteral( "Failed to replace %1: %2" ).arg( dst, QString::fromStdString( ec.message() ) ) );
    return false;
  }
  return true;
}
