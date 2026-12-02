/***************************************************************************
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 2 of the License, or     *
 *   (at your option) any later version.                                   *
 *                                                                         *
 ***************************************************************************/

#ifndef AUDIORECORDERCONTROLLER_H
#define AUDIORECORDERCONTROLLER_H

#include <QObject>
#include <QPointer>
#include <QUrl>
#include <QMediaRecorder>
#include <QTimer>
#include <QHash>
#include <QPair>
#include <QSet>
#include <QUuid>
#include <QtQml/qqmlregistration.h>

#include <memory>
#include <optional>

#include "attributecontroller.h"
#include "qgsproject.h"

class QAudioInput;
class QMediaCaptureSession;

/**
 * Records audio for attachment fields of a feature form.
 *
 * It lives in the form page, not in the field editor, because form editors are list delegates
 * that get destroyed when scrolled out of view, while the recording must keep running.
 * The field editor and the form header bind to its state, so a re-created editor picks it back up.
 *
 * The recording is written to a temporary file. When it is finished, the file is registered as
 * the pending audio of the field. The form moves the pending files to the target folders of their
 * fields right before the feature is saved (movePendingAudio()) and removes them when the changes
 * are discarded (discardAllPendingAudio()).
 *
 * Only one recording runs at a time and only while the app is in the foreground.
 * It can be paused and resumed. A paused recording is finished and kept when another field starts recording.
 */
class AudioRecorderController : public QObject
{
    Q_OBJECT
    QML_ELEMENT

    Q_PROPERTY( AttributeController *attributeController READ attributeController WRITE setAttributeController NOTIFY attributeControllerChanged )
    Q_PROPERTY( QgsProject *project READ project WRITE setProject NOTIFY projectChanged ) // to resolve the folders of the audio fields
    Q_PROPERTY( bool hasActiveRecording READ hasActiveRecording NOTIFY hasActiveRecordingChanged ) // recording or paused
    Q_PROPERTY( bool isPaused READ isPaused NOTIFY isPausedChanged )
    Q_PROPERTY( qint64 duration READ duration NOTIFY durationChanged ) // milliseconds
    Q_PROPERTY( QString activeFieldItemId READ activeFieldItemId NOTIFY activeFieldItemIdChanged )
    Q_PROPERTY( QString activeFieldTitle READ activeFieldTitle NOTIFY activeFieldItemIdChanged ) // title of the field being recorded, for messages

  public:
    // Recordings have no length limit. A recording that runs this long may be forgotten, so the user is reminded,
    // once early and then every interval, and can stop it from the reminder
    static constexpr qint64 FIRST_REMINDER_MS = 10 * 60 * 1000;
    static constexpr qint64 REMINDER_INTERVAL_MS = 30 * 60 * 1000;

    explicit AudioRecorderController( QObject *parent = nullptr );
    ~AudioRecorderController() override;

    AttributeController *attributeController() const;
    void setAttributeController( AttributeController *controller );

    QgsProject *project() const;
    void setProject( QgsProject *project );

    bool hasActiveRecording() const;
    bool isPaused() const;
    qint64 duration() const;
    QString activeFieldItemId() const;
    QString activeFieldTitle() const;

    /**
     * Starts recording for the field, asks for the microphone permission first if needed.
     * Only one field records at a time: while another field records, emits recordingBusy() instead.
     * If the recording of another field is paused, it is finished and kept first, then this one starts.
     * \param fileToReplace absolute path of the field's current file when re-recording, it is removed
     *        when the feature is saved, but only if the new recording is kept
     */
    Q_INVOKABLE void startRecording( const QString &fieldItemId, const QString &fieldTitle = QString(), const QString &fileToReplace = QString() );

    // pauses the recording, the microphone is not listened to until it is resumed
    Q_INVOKABLE void pauseRecording();

    // continues a paused recording in the same file
    Q_INVOKABLE void resumeRecording();

    // stops the recording and keeps the file
    Q_INVOKABLE void stopRecording();

    // stops the recording and removes the file
    Q_INVOKABLE void discardRecording();

    // stops the recording, keeps the file and tells the user why with recordingInterrupted()
    Q_INVOKABLE void interruptRecording( const QString &message );

    /**
     * To be called before another activity is opened over the app (camera, gallery, file picker).
     * On Android that suspends the app, which would stop the recording. Returns true and emits recordingBusy()
     * if a recording is running there, the caller should not open the activity then.
     */
    Q_INVOKABLE bool blockExternalActivity();

    // copies an audio file chosen from the device to a temporary file and assigns it to the field,
    // emits importFailed() with the reason if it cannot
    Q_INVOKABLE bool importAudio( const QString &fieldItemId, const QUrl &source );

    /**
     * Registers an audio file kept in a temporary location (a finished recording or a copy of a file chosen from the device)
     * for the field. The field value is set to the path the file will have in the target folder. The file is moved there
     * by movePendingAudio() and removed when the changes are discarded or the value is replaced.
     * \param preferredName file name to use in the target folder, a timestamp based name is used if empty
     */
    bool addPendingAudio( const QString &formItemId, const QString &tempFilePath, const QString &preferredName = QString() );

    // returns the file of the field's pending audio, empty if the field has none
    QString pendingAudioPath( const QString &formItemId ) const;

    // removes the file of the field's pending audio
    Q_INVOKABLE void discardPendingAudio( const QString &formItemId );

    // removes the file once the feature is saved, the file is kept if the changes are discarded
    Q_INVOKABLE void scheduleFileRemoval( const QString &absolutePath );

    /**
     * Moves the pending audio files to the folders resolved from the feature's current values, to be called right
     * before the feature is saved. The files stay registered until the feature is committed, so a failed save
     * followed by discardAllPendingAudio() does not leave them in the project.
     * Returns false if a file could not be moved, it is kept where it is and the feature must not be saved.
     */
    Q_INVOKABLE bool movePendingAudio();

    // removes all pending audio files and forgets the scheduled removals, to be called when the changes are discarded
    Q_INVOKABLE void discardAllPendingAudio();

    /**
     * Returns where the field being recorded is in the form: "tab" and "row" in the tab's form model.
     * Empty if nothing records or the field is not in the form at the moment, e.g. hidden by its visibility expression.
     */
    Q_INVOKABLE QVariantMap activeFieldLocation() const;

    // returns the file to play for the field: the temporary file of an unsaved recording, otherwise the given path
    Q_INVOKABLE QString playbackPath( const QString &fieldItemId, const QString &absolutePath ) const;

    // returns true if the device has an audio input
    static bool hasMicrophone();

    // returns true if the file has one of the supported audio suffixes
    static bool isSupportedAudioFile( const QString &path );

    // name filters for the file picker, e.g. "*.m4a"
    Q_INVOKABLE static QStringList audioNameFilters();

    //! folder for recordings and imported files until the feature is saved
    static QString temporaryAudioDir();

    //! removes files left in the temporary folder by a previous run of the app, to be called on start
    static void removeTemporaryFiles();

  signals:
    void attributeControllerChanged();
    void projectChanged();
    void hasActiveRecordingChanged();
    void isPausedChanged();
    void durationChanged();
    void activeFieldItemIdChanged();

    //! recording was requested for a field while another field records
    void recordingBusy( const QString &fieldItemId );

    // A recording that is not discarded ends with exactly one of recordingFinished() or recordingFailed().
    // They are emitted after hasActiveRecording turned false, so the form can save or close from them.

    //! the file is kept and assigned to the field
    void recordingFinished( const QString &fieldItemId );
    void recordingFailed( const QString &fieldItemId, const QString &message );
    //! the app stopped the recording (background, interruption), the file recorded so far is kept
    void recordingInterrupted( const QString &fieldItemId, const QString &message );
    //! the audio file chosen from the device could not be assigned to the field
    void importFailed( const QString &fieldItemId, const QString &message );
    //! emitted at FIRST_REMINDER_MS of recording, then at every full REMINDER_INTERVAL_MS, the recording continues
    void stillRecordingReminder( qint64 duration );
    void microphonePermissionDenied();

  private slots:
    void onRecorderStateChanged( QMediaRecorder::RecorderState state );
    void onRecorderError( QMediaRecorder::Error error, const QString &errorString );
    void onRecorderDurationChanged( qint64 duration );
    void onApplicationStateChanged( Qt::ApplicationState state );
    void onWatchdogTimeout();
    void onChangesCommitted();

  private:
    // a recording whose duration does not advance for this long was interrupted (phone call, another app took the microphone)
    static constexpr int STALLED_TIMEOUT_MS = 8000;
    // the recorder should report it stopped long before this
    static constexpr int STOP_TIMEOUT_MS = 10000;

    //! a recording asked for by a field that has to wait before it can start
    struct RecordingRequest
    {
      QString fieldItemId;
      QString fieldTitle;
      QString fileToReplace;
    };

    enum class State
    {
      Idle,
      Recording,
      Paused,
      Stopping
    };

    void setupRecorder();
    void record( const QString &fieldItemId, const QString &fieldTitle, const QString &fileToReplace );
    void finishRecording();
    void setState( State state );
    void setActiveField( const QString &fieldItemId, const QString &fieldTitle );
    void setDuration( qint64 duration );
    //! resolves the folder of the field's files and the prefix its values are relative to
    void resolvePaths( const QVariantMap &config, QString &targetDir, QString &prefix ) const;

    QPointer<AttributeController> mAttributeController; // not owned
    QPointer<QgsProject> mProject; // not owned

    // created on the first recording, so the audio device is not touched by forms without audio fields
    std::unique_ptr<QAudioInput> mAudioInput;
    std::unique_ptr<QMediaRecorder> mRecorder;
    std::unique_ptr<QMediaCaptureSession> mCaptureSession;

    State mState = State::Idle;
    QString mActiveFieldItemId;
    QString mActiveFieldTitle;
    QString mOutputPath;
    qint64 mDuration = 0;
    bool mDiscardRequested = false;
    qint64 mNextReminderMs = FIRST_REMINDER_MS;
    QString mInterruptionMessage;
    // kept here and not in the field editor, which can be scrolled out of view while recording
    QString mFileToReplace;

    // recording waiting for the app to come back to the foreground after the permission was granted
    std::optional<RecordingRequest> mRecordingAfterPermission;
    bool mPermissionRequestPending = false;

    // recording of another field that starts once the paused one is finished
    std::optional<RecordingRequest> mRecordingAfterPause;

    //! audio files of the feature that are not committed yet, per form item: field value and absolute path of the file,
    //! which is in the temporary folder, or already in the target folder if the save failed after moving it
    QHash<QUuid, QPair<QString, QString>> mPendingAudio;
    //! files removed by the user in the form, deleted once the feature is saved
    QSet<QString> mFilesToRemove;

    // stops a recording that got stuck: no sound while recording or no answer from the recorder while stopping
    QTimer mWatchdog;

    friend class TestAudioRecorder;
};

#endif // AUDIORECORDERCONTROLLER_H
