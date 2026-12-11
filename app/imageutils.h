/***************************************************************************
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 2 of the License, or     *
 *   (at your option) any later version.                                   *
 *                                                                         *
 ***************************************************************************/

#ifndef IMAGEUTILS_H
#define IMAGEUTILS_H

#include <QDateTime>
#include <QImage>
#include <QObject>
#include <QRect>
#include <QString>
#include <QtQml/qqmlregistration.h>

#include <limits>

class ImageUtils : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON

  public:
    explicit ImageUtils( QObject *parent = nullptr ) : QObject( parent ) {}
    ~ImageUtils() override = default;

    /**
     * Copies EXIF metadata from sourceImage to targetImage.
     * \note Developers need to make sure the paths don't reference the same file, it will cause empty metadata
     */
    static bool copyExifMetadata( const QString &sourceImage, const QString &targetImage );

    /**
     * Rescales image to the given quality taking into account its orientation
     * and preserving EXIF metadata.
     */
    static bool rescale( const QString &path, int quality );

    /**
     * Removes orientation metadata, which is necessary when copying an image which is already rotated.
     * \param sourceImage path to image
     * \return bool if successful
     */
    static bool clearOrientationMetadata( const QString &sourceImage );

    /**
     * Saves a white PNG image of the given size, creates the directory if needed.
     * \return bool if successful
     */
    Q_INVOKABLE static bool createBlankImage( const QString &path, int width, int height );

    /**
     * Returns the part of the image inside the rectangle, with a white padding around it relative to its size.
     * Returns the image unchanged if the rectangle does not overlap it.
     */
    static QImage cropWithPadding( const QImage &image, const QRect &rect );

    /**
     * Writes a timestamp in UTC and the GPS position to the image's EXIF metadata. An unknown position or altitude is NaN and is not written.
     * \return bool if successful
     */
    Q_INVOKABLE static bool writeGpsAndTimestamp( const QString &path, const QDateTime &dateTime,
        double latitude = std::numeric_limits<double>::quiet_NaN(),
        double longitude = std::numeric_limits<double>::quiet_NaN(),
        double altitude = std::numeric_limits<double>::quiet_NaN() );

  private:
    // converts decimal degrees to the degrees, minutes and seconds rationals used by GPS EXIF tags
    static QString degreesToExifDms( double value );
};

#endif // IMAGEUTILS_H
