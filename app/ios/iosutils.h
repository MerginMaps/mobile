/***************************************************************************
  iosutils.h
  --------------------------------------
  Date                 : Sept 2019
  Copyright            : (C) 2019 by Peter Petrik
  Email                : zilolv at gmail dot com
 ***************************************************************************
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 2 of the License, or     *
 *   (at your option) any later version.                                   *
 *                                                                         *
 ***************************************************************************/

#ifndef IOSUTILS_H
#define IOSUTILS_H

#include <QObject>

#include "iosimagepicker.h"
#include "position/positionkit.h"
#include "compass.h"

class IosUtils: public QObject
{
    Q_OBJECT

    Q_PROPERTY( bool isIos READ isIos CONSTANT )
    Q_PROPERTY( IOSImagePicker *mImagePicker READ imagePicker )
    Q_PROPERTY( PositionKit *positionKit MEMBER mPositionKit NOTIFY positionKitChanged )
    Q_PROPERTY( Compass *compass MEMBER mCompass NOTIFY compassChanged )

  public:
    explicit IosUtils( QObject *parent = nullptr );
    bool isIos() const;

    Q_INVOKABLE void callImagePicker( const QString &targetPath, const QString &code = "" );
    Q_INVOKABLE void callCamera( const QString &targetPath, const QString &code = "" );
    IOSImagePicker *imagePicker() const;
    static QString readExif( const QString &filepath, const QString &tag );

    Q_INVOKABLE static bool openFile( const QString &filePath );

    static Q_INVOKABLE QString getManufacturer();
    static Q_INVOKABLE QString getDeviceModel();

    /**
     * Returns the device language with the region, e.g. "en_SK", empty when it can't be read.
     * Unlike QLocale::system(), it is not changed by the per-app language set in the iOS settings.
     */
    static QString systemLanguage();

#ifdef Q_OS_IOS
    static Q_INVOKABLE void vibrate();

    //! Short haptic tap, much cheaper than vibrate() so it is safe to use during gestures
    static Q_INVOKABLE void impactFeedback();

    //! Wakes up the haptic hardware so that the following impactFeedback() has no delay
    static Q_INVOKABLE void prepareImpactFeedback();

    //! Starts logging of low memory warnings, thermal and low power state changes and uncaught Objective-C exceptions
    static void logSystemEvents();
#endif

  signals:
    void imageSelected( const QString &imagePath, const QString &code );
    void notifyError( const QString &message );
    void positionKitChanged();
    void compassChanged();

  private:
    IOSImagePicker *mImagePicker = nullptr;
    PositionKit *mPositionKit = nullptr;
    Compass *mCompass = nullptr;

    QString mLastCode;
    /**
     * Calls the objective-c function to disable idle timer to prevent screen from sleeping.
     */
    void setIdleTimerDisabled();

    /**
     * Sets the shared audio session category to Ambient, so the app's audio (haptic sounds,
     * Qt Multimedia audio units) mixes with other apps' audio instead of interrupting it.
     */
    void setAudioSessionMixWithOthers();

    static QString getManufacturerImpl();
    static QString getDeviceModelImpl();
    static QString systemLanguageImpl();
    static bool openFileImpl( const QString &filePath );
};

#endif // IOSUTILS_H
