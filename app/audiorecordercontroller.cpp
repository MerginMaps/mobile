/***************************************************************************
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 2 of the License, or     *
 *   (at your option) any later version.                                   *
 *                                                                         *
 ***************************************************************************/

#include "audiorecordercontroller.h"

#include <QAudioDevice>
#include <QAudioInput>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QMediaCaptureSession>
#include <QMediaDevices>
#include <QMediaFormat>
#include <QPermissions>
#include <QUuid>

#include <utility>

#include "coreutils.h"
#include "inpututils.h"
#include "featurelayerpair.h"
#include "attributeformmodel.h"
#include "attributeformproxymodel.h"

#include "qgsproject.h"

namespace
{
  // speech quality, about 0.5 MB per minute
  constexpr int AUDIO_SAMPLE_RATE = 44100;
  constexpr int AUDIO_BIT_RATE = 64000;
  constexpr int AUDIO_CHANNEL_COUNT = 1;

  const QStringList &supportedAudioSuffixes()
  {
    static const QStringList suffixes =
    {
      QStringLiteral( "m4a" ),
      QStringLiteral( "aac" ),
      QStringLiteral( "mp3" ),
      QStringLiteral( "wav" ),
      QStringLiteral( "ogg" ),
      QStringLiteral( "opus" ),
      QStringLiteral( "flac" )
    };
    return suffixes;
  }

  /**
   * AAC in .m4a plays natively on Android, iOS, in QGIS and in browsers, but the file only plays once the
   * recorder finalises it. On Android we record ADTS (.aac) instead, which plays up to the last written frame,
   * so a recording cut off by a crash or a stuck recorder is not lost. The iOS backend cannot write ADTS.
   */
  QMediaFormat recordingFormat()
  {
#ifdef Q_OS_ANDROID
    QMediaFormat adts( QMediaFormat::AAC );
    adts.setAudioCodec( QMediaFormat::AudioCodec::AAC );
    if ( adts.isSupported( QMediaFormat::Encode ) )
      return adts;
#endif

    QMediaFormat mpeg4( QMediaFormat::MPEG4 );
    mpeg4.setAudioCodec( QMediaFormat::AudioCodec::AAC );
    return mpeg4;
  }
}

AudioRecorderController::AudioRecorderController( QObject *parent )
  : QObject( parent )
{
  if ( QGuiApplication *app = qobject_cast<QGuiApplication *>( QCoreApplication::instance() ) )
  {
    connect( app, &QGuiApplication::applicationStateChanged, this, &AudioRecorderController::onApplicationStateChanged );
  }

  mWatchdog.setSingleShot( true );
  connect( &mWatchdog, &QTimer::timeout, this, &AudioRecorderController::onWatchdogTimeout );
}

AudioRecorderController::~AudioRecorderController()
{
  // the form is closing, an unfinished recording is never assigned to a field
  if ( mRecorder && mState != State::Idle )
  {
    mRecorder->disconnect( this );
    mRecorder->stop();
    QFile::remove( mOutputPath );

    // the recorder can adjust the file name
    const QString actualPath = mRecorder->actualLocation().toLocalFile();
    if ( !actualPath.isEmpty() && actualPath != mOutputPath )
    {
      QFile::remove( actualPath );
    }
  }

  // recordings that were not saved with the feature
  discardAllPendingAudio();
}

AttributeController *AudioRecorderController::attributeController() const
{
  return mAttributeController;
}

void AudioRecorderController::setAttributeController( AttributeController *controller )
{
  if ( mAttributeController == controller )
    return;

  if ( mAttributeController )
  {
    disconnect( mAttributeController.data(), nullptr, this, nullptr );
  }

  mAttributeController = controller;

  if ( mAttributeController )
  {
    connect( mAttributeController.data(), &AttributeController::changesCommited, this, &AudioRecorderController::onChangesCommitted );
  }
  emit attributeControllerChanged();
}

QgsProject *AudioRecorderController::project() const
{
  return mProject;
}

void AudioRecorderController::setProject( QgsProject *project )
{
  if ( mProject == project )
    return;

  mProject = project;
  emit projectChanged();
}

bool AudioRecorderController::hasActiveRecording() const
{
  return mState != State::Idle;
}

bool AudioRecorderController::isPaused() const
{
  return mState == State::Paused;
}

qint64 AudioRecorderController::duration() const
{
  return mDuration;
}

QString AudioRecorderController::activeFieldItemId() const
{
  return mActiveFieldItemId;
}

QString AudioRecorderController::activeFieldTitle() const
{
  return mActiveFieldTitle;
}

qint64 AudioRecorderController::maximumDuration() const
{
  return MAXIMUM_DURATION_MS;
}

void AudioRecorderController::startRecording( const QString &fieldItemId, const QString &fieldTitle, const QString &fileToReplace )
{
  if ( fieldItemId.isEmpty() )
    return;

  if ( !mAttributeController )
  {
    CoreUtils::log( QStringLiteral( "Audio recorder" ), QStringLiteral( "Cannot record without an attribute controller" ) );
    emit recordingFailed( fieldItemId, tr( "Could not start the recording" ) );
    return;
  }

  if ( mState != State::Idle )
  {
    if ( mActiveFieldItemId == fieldItemId )
      return;

    if ( mState == State::Paused )
    {
      // a paused recording does not block the other fields: it is finished and kept,
      // the new recording starts once its file is assigned, see finishRecording()
      mNextFieldItemId = fieldItemId;
      mNextFieldTitle = fieldTitle;
      mNextFileToReplace = fileToReplace;
      stopRecording();
      return;
    }

    emit recordingBusy( fieldItemId );
    return;
  }

  // the system dialog is on its way, a second tap must not ask again
  if ( mPermissionRequestPending )
    return;

  const QMicrophonePermission permission;
  switch ( qApp->checkPermission( permission ) )
  {
    case Qt::PermissionStatus::Undetermined:
      mPermissionRequestPending = true;
      qApp->requestPermission( permission, this, [this, fieldItemId, fieldTitle, fileToReplace]( const QPermission & result )
      {
        mPermissionRequestPending = false;

        if ( result.status() != Qt::PermissionStatus::Granted )
        {
          emit microphonePermissionDenied();
        }
        else if ( QGuiApplication::applicationState() == Qt::ApplicationActive )
        {
          record( fieldItemId, fieldTitle, fileToReplace );
        }
        else
        {
          // Android delivers the result while the permission dialog still covers the app,
          // start once the app is in the foreground again
          mPendingFieldItemId = fieldItemId;
          mPendingFieldTitle = fieldTitle;
          mPendingFileToReplace = fileToReplace;
        }
      } );
      return;
    case Qt::PermissionStatus::Denied:
      emit microphonePermissionDenied();
      return;
    case Qt::PermissionStatus::Granted:
      break;
  }

  record( fieldItemId, fieldTitle, fileToReplace );
}

void AudioRecorderController::pauseRecording()
{
  if ( mState != State::Recording )
    return;

  if ( mRecorder )
  {
    mRecorder->pause();

    // not every backend can pause, the recording continues then and must not be shown as paused
    if ( mRecorder->recorderState() != QMediaRecorder::PausedState )
    {
      CoreUtils::log( QStringLiteral( "Audio recorder" ), QStringLiteral( "The recording could not be paused" ) );
      return;
    }
  }
  setState( State::Paused );
}

void AudioRecorderController::resumeRecording()
{
  if ( mState != State::Paused )
    return;

  // the state changes before the recorder continues, the same way as when the recording starts
  setState( State::Recording );

  if ( mRecorder )
  {
    mRecorder->record();
  }
}

void AudioRecorderController::stopRecording()
{
  if ( mState != State::Recording && mState != State::Paused )
    return;

  setState( State::Stopping );

  if ( mRecorder )
  {
    mRecorder->stop();
  }

  // some backends report the stopped state synchronously, some never do when nothing was recorded
  if ( ( !mRecorder || mRecorder->recorderState() == QMediaRecorder::StoppedState ) && mState == State::Stopping )
  {
    finishRecording();
  }
}

void AudioRecorderController::interruptRecording( const QString &message )
{
  if ( mState != State::Recording && mState != State::Paused )
    return;

  if ( mInterruptionMessage.isEmpty() )
  {
    mInterruptionMessage = message;
  }
  clearNextRecording();
  stopRecording();
}

bool AudioRecorderController::blockExternalActivity()
{
#ifdef Q_OS_ANDROID
  // another activity suspends the app and there is no background recording
  if ( mState != State::Idle )
  {
    emit recordingBusy( QString() );
    return true;
  }
#endif
  return false;
}

void AudioRecorderController::discardRecording()
{
  if ( mState == State::Idle )
    return;

  mDiscardRequested = true;
  clearNextRecording();

  // does nothing if the recording is stopping already
  stopRecording();
}

void AudioRecorderController::clearNextRecording()
{
  mNextFieldItemId.clear();
  mNextFieldTitle.clear();
  mNextFileToReplace.clear();
}

bool AudioRecorderController::importAudio( const QString &fieldItemId, const QUrl &source )
{
  if ( !mAttributeController || fieldItemId.isEmpty() )
    return false;

  // content:// URIs on Android are opened by QFile directly
  const QString sourcePath = source.isLocalFile() ? source.toLocalFile() : source.toString();
  const QString fileName = QFileInfo( sourcePath ).fileName();

  if ( !isSupportedAudioFile( fileName ) )
  {
    CoreUtils::log( QStringLiteral( "Audio recorder" ), QStringLiteral( "Unsupported audio file %1" ).arg( sourcePath ) );
    return false;
  }

  if ( !QDir().mkpath( temporaryAudioDir() ) )
  {
    CoreUtils::log( QStringLiteral( "Audio recorder" ), QStringLiteral( "Could not create directory %1" ).arg( temporaryAudioDir() ) );
    return false;
  }

  const QString tempPath = QDir( temporaryAudioDir() ).filePath( QStringLiteral( "%1.%2" ).arg( QUuid::createUuid().toString( QUuid::WithoutBraces ), QFileInfo( fileName ).suffix().toLower() ) );

  if ( !QFile::copy( sourcePath, tempPath ) )
  {
    CoreUtils::log( QStringLiteral( "Audio recorder" ), QStringLiteral( "Could not copy audio file from %1 to %2" ).arg( sourcePath, tempPath ) );
    return false;
  }

  if ( !addPendingAudio( fieldItemId, tempPath, fileName ) )
  {
    QFile::remove( tempPath );
    return false;
  }

  return true;
}

QString AudioRecorderController::playbackPath( const QString &fieldItemId, const QString &absolutePath ) const
{
  const QString pending = pendingAudioPath( fieldItemId );
  return pending.isEmpty() ? absolutePath : pending;
}

bool AudioRecorderController::addPendingAudio( const QString &formItemId, const QString &tempFilePath, const QString &preferredName )
{
  if ( !mProject )
  {
    CoreUtils::log( QStringLiteral( "Audio" ), QStringLiteral( "Cannot resolve the folder of the audio file without a project" ) );
    return false;
  }

  const QUuid id = QUuid::fromString( formItemId );
  const FormItem *item = mAttributeController ? mAttributeController->formItem( id ) : nullptr;
  if ( !item || item->type() != FormItem::Field )
  {
    CoreUtils::log( QStringLiteral( "Audio" ), QStringLiteral( "Could not find the field %1 for the audio file" ).arg( formItemId ) );
    return false;
  }

  const QFileInfo tempFile( tempFilePath );
  if ( !tempFile.isFile() )
  {
    CoreUtils::log( QStringLiteral( "Audio" ), QStringLiteral( "Audio file %1 does not exist" ).arg( tempFilePath ) );
    return false;
  }

  QString targetDir, prefix;
  resolvePaths( item->editorWidgetConfig(), targetDir, prefix );

  QString fileName = InputUtils::sanitizeNode( preferredName );
  if ( fileName.trimmed().isEmpty() )
  {
    fileName = QStringLiteral( "audio_%1" ).arg( QDateTime::currentDateTime().toString( QStringLiteral( "yyyyMMdd_HHmmss" ) ) );
    if ( !tempFile.suffix().isEmpty() )
      fileName += QStringLiteral( "." ) + tempFile.suffix();
  }

  const QString dst = CoreUtils::findUniquePath( InputUtils::getAbsolutePath( fileName, targetDir ) );
  const QString value = InputUtils::getRelativePath( dst, prefix );

  // e.g. paths are stored relative to the project and the default path is outside of it
  if ( value.isEmpty() )
  {
    CoreUtils::log( QStringLiteral( "Audio" ), QStringLiteral( "Could not make the path of %1 relative to %2" ).arg( dst, prefix ) );
    return false;
  }

  // a new recording replaces the previous one that was not saved yet
  const auto existing = mPendingAudio.constFind( id );
  if ( existing != mPendingAudio.constEnd() && existing.value().second != tempFile.absoluteFilePath() )
  {
    discardPendingAudio( formItemId );
  }

  mPendingAudio.insert( id, { value, tempFile.absoluteFilePath() } );
  mAttributeController->setFormValue( id, value );
  return true;
}

QString AudioRecorderController::pendingAudioPath( const QString &formItemId ) const
{
  const QUuid id = QUuid::fromString( formItemId );
  const auto it = mPendingAudio.constFind( id );
  if ( it == mPendingAudio.constEnd() )
    return QString();

  const FormItem *item = mAttributeController ? mAttributeController->formItem( id ) : nullptr;
  if ( !item || item->rawValue().toString() != it.value().first )
    return QString();

  return it.value().second;
}

void AudioRecorderController::discardPendingAudio( const QString &formItemId )
{
  const auto it = mPendingAudio.find( QUuid::fromString( formItemId ) );
  if ( it == mPendingAudio.end() )
    return;

  InputUtils::removeFile( it.value().second );
  mPendingAudio.erase( it );
}

void AudioRecorderController::scheduleFileRemoval( const QString &absolutePath )
{
  if ( !absolutePath.isEmpty() )
  {
    mFilesToRemove.insert( absolutePath );
  }
}

bool AudioRecorderController::movePendingAudio()
{
  if ( !mAttributeController || !mProject )
    return mPendingAudio.isEmpty();

  bool allMoved = true;
  QVector<QPair<QUuid, QString>> changedValues;
  const QgsFeature feature = mAttributeController->featureLayerPair().feature();

  auto it = mPendingAudio.begin();
  while ( it != mPendingAudio.end() )
  {
    const QString currentPath = it.value().second;
    const FormItem *item = mAttributeController->formItem( it.key() );

    // the user removed or replaced the recording
    if ( !item || feature.attribute( item->fieldIndex() ).toString() != it.value().first )
    {
      InputUtils::removeFile( currentPath );
      it = mPendingAudio.erase( it );
      continue;
    }

    QString targetDir, prefix;
    resolvePaths( item->editorWidgetConfig(), targetDir, prefix );

    const QString fileName = QFileInfo( it.value().first ).fileName();
    QString dst = QDir::cleanPath( InputUtils::getAbsolutePath( fileName, targetDir ) );

    // the file is already in place when a previous save moved it and then failed
    if ( dst != QDir::cleanPath( currentPath ) )
    {
      dst = CoreUtils::findUniquePath( dst );

      // QFile::rename falls back to copy and remove when the temporary folder is on another volume
      if ( !InputUtils::renameFile( currentPath, dst ) )
      {
        // the file stays registered where it is, so nothing is lost and the save can be repeated
        CoreUtils::log( QStringLiteral( "Audio" ), QStringLiteral( "Could not move audio file from %1 to %2" ).arg( currentPath, dst ) );
        allMoved = false;
        ++it;
        continue;
      }
    }

    // the file stays registered until the feature is committed,
    // so a failed save followed by discarding the changes does not leave it in the project
    const QString newValue = InputUtils::getRelativePath( dst, prefix );
    if ( newValue != it.value().first )
    {
      changedValues.append( { it.key(), newValue } );
    }
    it.value() = { newValue, dst };
    ++it;
  }

  // set once the iteration is over, the form reacts to the new values
  for ( const QPair<QUuid, QString> &changedValue : std::as_const( changedValues ) )
  {
    mAttributeController->setFormValue( changedValue.first, changedValue.second );
  }

  return allMoved;
}

void AudioRecorderController::discardAllPendingAudio()
{
  for ( auto it = mPendingAudio.constBegin(); it != mPendingAudio.constEnd(); ++it )
  {
    InputUtils::removeFile( it.value().second );
  }
  mPendingAudio.clear();

  // files the user removed in the form stay in the project
  mFilesToRemove.clear();
}

void AudioRecorderController::onChangesCommitted()
{
  // the audio files are part of the saved feature now
  mPendingAudio.clear();

  for ( const QString &path : std::as_const( mFilesToRemove ) )
  {
    InputUtils::removeFile( path );
  }
  mFilesToRemove.clear();
}

void AudioRecorderController::resolvePaths( const QVariantMap &config, QString &targetDir, QString &prefix ) const
{
  const QString homePath = mProject ? mProject->homePath() : QString();
  const int relativeStorage = config.value( QStringLiteral( "RelativeStorage" ) ).toInt();

  const AttributeController *parentController = mAttributeController->parentController();
  const FeatureLayerPair parentPair = parentController ? parentController->featureLayerPair() : FeatureLayerPair();

  targetDir = InputUtils::resolveTargetDir( homePath, config, mAttributeController->featureLayerPair(), parentPair, mProject.data() );

  // the folder can depend on values not filled in yet, it is resolved again when the feature is saved
  if ( targetDir.isEmpty() )
  {
    targetDir = homePath;
  }

  prefix = InputUtils::resolvePrefixForRelativePath( relativeStorage, homePath, targetDir );
}


QVariantMap AudioRecorderController::activeFieldLocation() const
{
  if ( !mAttributeController || mActiveFieldItemId.isEmpty() )
    return QVariantMap();

  for ( int tab = 0; tab < mAttributeController->tabCount(); ++tab )
  {
    const AttributeFormProxyModel *formModel = mAttributeController->attributeFormProxyModelForTab( tab );
    if ( !formModel )
      continue;

    for ( int row = 0; row < formModel->rowCount(); ++row )
    {
      if ( formModel->data( formModel->index( row, 0 ), AttributeFormModel::FormItemId ).toString() == mActiveFieldItemId )
      {
        return { { QStringLiteral( "tab" ), tab }, { QStringLiteral( "row" ), row } };
      }
    }
  }

  return QVariantMap();
}

bool AudioRecorderController::hasMicrophone()
{
  return !QMediaDevices::audioInputs().isEmpty();
}

bool AudioRecorderController::isSupportedAudioFile( const QString &path )
{
  return supportedAudioSuffixes().contains( QFileInfo( path ).suffix().toLower() );
}

QStringList AudioRecorderController::audioNameFilters()
{
  QStringList filters;
  for ( const QString &suffix : supportedAudioSuffixes() )
  {
    filters << QStringLiteral( "*.%1" ).arg( suffix );
  }
  return filters;
}

QString AudioRecorderController::temporaryAudioDir()
{
  return QDir::temp().absoluteFilePath( QStringLiteral( "mergin-audio" ) );
}

void AudioRecorderController::removeTemporaryFiles()
{
  // nothing in there belongs to a form anymore, e.g. after the app was closed with a form open
  QDir dir( temporaryAudioDir() );
  const qsizetype leftovers = dir.entryList( QDir::Files ).count();
  if ( leftovers > 0 )
  {
    CoreUtils::log( QStringLiteral( "Audio recorder" ), QStringLiteral( "Removing %1 unsaved audio file(s) left by the previous run" ).arg( leftovers ) );
  }
  dir.removeRecursively();
}

void AudioRecorderController::onWatchdogTimeout()
{
  if ( mState == State::Recording )
  {
    CoreUtils::log( QStringLiteral( "Audio recorder" ), QStringLiteral( "No sound recorded for %1 ms, stopping" ).arg( STALLED_TIMEOUT_MS ) );
    interruptRecording( tr( "Recording stopped because the microphone was interrupted" ) );
  }
  else if ( mState == State::Stopping )
  {
    // keep what was written instead of leaving the form stuck
    CoreUtils::log( QStringLiteral( "Audio recorder" ), QStringLiteral( "The recorder did not report it stopped, finishing anyway" ) );
    finishRecording();
  }
}

void AudioRecorderController::onRecorderStateChanged( QMediaRecorder::RecorderState state )
{
  if ( state == QMediaRecorder::StoppedState && mState != State::Idle )
  {
    finishRecording();
  }
}

void AudioRecorderController::onRecorderError( QMediaRecorder::Error error, const QString &errorString )
{
  if ( error == QMediaRecorder::NoError )
    return;

  CoreUtils::log( QStringLiteral( "Audio recorder" ), QStringLiteral( "Recording error %1: %2" ).arg( static_cast<int>( error ) ).arg( errorString ) );

  if ( mState == State::Idle )
    return;

  // e.g. another app took the microphone, keep what was recorded so far
  if ( mInterruptionMessage.isEmpty() )
  {
    mInterruptionMessage = tr( "Recording stopped: %1" ).arg( errorString );
  }

  if ( mState == State::Recording || mState == State::Paused )
  {
    stopRecording();
  }
  else if ( mRecorder->recorderState() == QMediaRecorder::StoppedState )
  {
    finishRecording();
  }
}

void AudioRecorderController::onRecorderDurationChanged( qint64 duration )
{
  if ( mState != State::Recording )
    return;

  // sound is coming in
  if ( duration != mDuration )
  {
    mWatchdog.start( STALLED_TIMEOUT_MS );
  }

  setDuration( duration );

  if ( duration >= DURATION_WARNING_MS && !mDurationWarningEmitted )
  {
    mDurationWarningEmitted = true;
    emit maximumDurationWarning();
  }

  if ( duration >= MAXIMUM_DURATION_MS )
  {
    mInterruptionMessage = tr( "Recording stopped after reaching the maximum length of %1 minutes" ).arg( MAXIMUM_DURATION_MS / 60000 );
    stopRecording();
  }
}

void AudioRecorderController::onApplicationStateChanged( Qt::ApplicationState state )
{
  if ( state == Qt::ApplicationActive )
  {
    // timers do not run while the app is suspended, give the recorder its full time again
    if ( mWatchdog.isActive() )
    {
      mWatchdog.start();
    }

    if ( !mPendingFieldItemId.isEmpty() )
    {
      const QString fieldItemId = std::exchange( mPendingFieldItemId, QString() );
      const QString fieldTitle = std::exchange( mPendingFieldTitle, QString() );
      const QString fileToReplace = std::exchange( mPendingFileToReplace, QString() );
      record( fieldItemId, fieldTitle, fileToReplace );
    }
    return;
  }

  // Inactive is only a short interruption that keeps the app on screen (system alerts such as
  // the permission dialog, Control Center, notification banners), the recording continues
  if ( state == Qt::ApplicationInactive )
    return;

  // the user left before the permission dialog flow finished
  mPendingFieldItemId.clear();
  mPendingFieldTitle.clear();
  mPendingFileToReplace.clear();

  // no background recording in v1, stop and keep the file
  interruptRecording( tr( "Recording stopped because the app went to the background" ) );
}

void AudioRecorderController::setupRecorder()
{
  mAudioInput = std::make_unique<QAudioInput>();
  mRecorder = std::make_unique<QMediaRecorder>();
  mCaptureSession = std::make_unique<QMediaCaptureSession>();

  mCaptureSession->setAudioInput( mAudioInput.get() );
  mCaptureSession->setRecorder( mRecorder.get() );

  mRecorder->setMediaFormat( recordingFormat() );
  mRecorder->setAudioChannelCount( AUDIO_CHANNEL_COUNT );
  mRecorder->setAudioSampleRate( AUDIO_SAMPLE_RATE );
  mRecorder->setAudioBitRate( AUDIO_BIT_RATE );
  mRecorder->setEncodingMode( QMediaRecorder::ConstantBitRateEncoding );

  connect( mRecorder.get(), &QMediaRecorder::recorderStateChanged, this, &AudioRecorderController::onRecorderStateChanged );
  connect( mRecorder.get(), &QMediaRecorder::errorOccurred, this, &AudioRecorderController::onRecorderError );
  connect( mRecorder.get(), &QMediaRecorder::durationChanged, this, &AudioRecorderController::onRecorderDurationChanged );
}

void AudioRecorderController::record( const QString &fieldItemId, const QString &fieldTitle, const QString &fileToReplace )
{
  // the permission callback can arrive after another recording started
  if ( mState != State::Idle )
    return;

  if ( !hasMicrophone() )
  {
    CoreUtils::log( QStringLiteral( "Audio recorder" ), QStringLiteral( "No audio input available" ) );
    emit recordingFailed( fieldItemId, tr( "No microphone found" ) );
    return;
  }

  if ( !QDir().mkpath( temporaryAudioDir() ) )
  {
    CoreUtils::log( QStringLiteral( "Audio recorder" ), QStringLiteral( "Could not create directory %1" ).arg( temporaryAudioDir() ) );
    emit recordingFailed( fieldItemId, tr( "Could not start the recording" ) );
    return;
  }

  if ( !mRecorder )
  {
    setupRecorder();
  }

  const QString suffix = mRecorder->mediaFormat().fileFormat() == QMediaFormat::AAC ? QStringLiteral( "aac" ) : QStringLiteral( "m4a" );
  const QString path = QDir( temporaryAudioDir() ).filePath( QStringLiteral( "%1.%2" ).arg( QUuid::createUuid().toString( QUuid::WithoutBraces ), suffix ) );

  mDiscardRequested = false;
  mDurationWarningEmitted = false;
  mInterruptionMessage.clear();
  mFileToReplace = fileToReplace;
  setDuration( 0 );
  mOutputPath = path;
  setActiveField( fieldItemId, fieldTitle );
  // the state changes before the recorder starts, so the players of the form release the audio session first
  setState( State::Recording );

  // errors can be reported synchronously from record(), they end up in finishRecording()
  mRecorder->setOutputLocation( QUrl::fromLocalFile( path ) );
  mRecorder->record();
}

void AudioRecorderController::finishRecording()
{
  const QString fieldItemId = mActiveFieldItemId;
  const QString interruptionMessage = mInterruptionMessage;
  const QString fileToReplace = std::exchange( mFileToReplace, QString() );

  QString path = mRecorder ? mRecorder->actualLocation().toLocalFile() : QString();
  if ( path.isEmpty() )
  {
    path = mOutputPath;
  }

  enum class Result { Finished, Discarded, Failed };
  Result result = Result::Finished;

  if ( mDiscardRequested )
  {
    QFile::remove( path );
    result = Result::Discarded;
  }
  else if ( QFileInfo( path ).size() <= 0 )
  {
    CoreUtils::log( QStringLiteral( "Audio recorder" ), QStringLiteral( "Recording produced no file at %1" ).arg( path ) );
    QFile::remove( path );
    result = Result::Failed;
  }
  else if ( !addPendingAudio( fieldItemId, path ) )
  {
    QFile::remove( path );
    result = Result::Failed;
  }
  else if ( !fileToReplace.isEmpty() )
  {
    // only a kept recording replaces the previous file, which stays in the project until the feature is saved
    scheduleFileRemoval( fileToReplace );
  }

  // the value is assigned and the replaced file is scheduled before the signals below,
  // so the form can save right from recordingFinished()
  mDiscardRequested = false;
  mInterruptionMessage.clear();
  setActiveField( QString(), QString() );
  mOutputPath.clear();
  setState( State::Idle );

  switch ( result )
  {
    case Result::Finished:
      if ( !interruptionMessage.isEmpty() )
      {
        emit recordingInterrupted( fieldItemId, interruptionMessage );
      }
      emit recordingFinished( fieldItemId );
      break;
    case Result::Discarded:
      break;
    case Result::Failed:
      emit recordingFailed( fieldItemId, tr( "Recording failed" ) );
      break;
  }

  // another field asked to record while this recording was paused, the permission is granted already
  if ( !mNextFieldItemId.isEmpty() && mState == State::Idle )
  {
    const QString nextFieldItemId = mNextFieldItemId;
    const QString nextFieldTitle = mNextFieldTitle;
    const QString nextFileToReplace = mNextFileToReplace;
    clearNextRecording();
    record( nextFieldItemId, nextFieldTitle, nextFileToReplace );
  }
}

void AudioRecorderController::setState( State state )
{
  const bool wasRecording = hasActiveRecording();
  const bool wasPaused = isPaused();
  mState = state;

  switch ( state )
  {
    case State::Recording:
      mWatchdog.start( STALLED_TIMEOUT_MS );
      break;
    case State::Stopping:
      mWatchdog.start( STOP_TIMEOUT_MS );
      break;
    case State::Paused: // no sound is expected
    case State::Idle:
      mWatchdog.stop();
      break;
  }

  if ( wasPaused != isPaused() )
  {
    emit isPausedChanged();
  }

  if ( wasRecording != hasActiveRecording() )
  {
    emit hasActiveRecordingChanged();
  }
}

void AudioRecorderController::setActiveField( const QString &fieldItemId, const QString &fieldTitle )
{
  if ( mActiveFieldItemId == fieldItemId && mActiveFieldTitle == fieldTitle )
    return;

  mActiveFieldItemId = fieldItemId;
  mActiveFieldTitle = fieldTitle;
  emit activeFieldItemIdChanged();
}


void AudioRecorderController::setDuration( qint64 duration )
{
  if ( mDuration == duration )
    return;

  mDuration = duration;
  emit durationChanged();
}
