/***************************************************************************
*                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 2 of the License, or     *
 *   (at your option) any later version.                                   *
 *                                                                         *
 ***************************************************************************/

#ifndef NMEAPARSER_H
#define NMEAPARSER_H

#include <qgsnmeaconnection.h>

#include <QElapsedTimer>

/**
 * NmeaParser is a big hack how to reuse QGIS NmeaConnection function in order to (a) keep ownership of bluetooth / TCP/UDP
 * socket, (b) do not have multiple unique_ptrs holding the same pointer and to avoid some possible crashes.
 *
 * Note: This way of reusing makes the parser highly dependent on QgsNmeaConnection class and any change inside the class
 * can lead to misbehavior's. See implementation of QgsNmeaConnection and QgsGpsConnection for more details.
 */
class NmeaParser : public QgsNmeaConnection
{
  public:
    NmeaParser();

    /**
     * Appends the nmea string to the not yet processed data from previous calls and returns gps position.
     * Incomplete sentences (without "\r\n" terminator) are kept and processed once the rest arrives.
     *
     * Satellites in view are the last complete (non-empty) list, because QgsNmeaConnection clears them
     * on every GSA sentence and refills them one GSV sentence at a time.
     */
    QgsGpsInformation parseNmeaString( const QString &nmeaString );

  private:
    // Called for every processed sentence, stores the satellites in view once they are complete
    void onSentenceProcessed( const QString &sentence );

    static constexpr int MAX_BUFFER_SIZE = 64 * 1024;
    // How long the last complete satellites in view are used when no new complete satellites arrive
    static constexpr int SATELLITES_IN_VIEW_TIMEOUT_MS = 15 * 1000;

    bool mLastSatInfoComplete = false; // satInfoComplete after the previously processed sentence
    QList<QgsSatelliteInfo> mCompleteSatellitesInView;
    bool mHasCompleteSatellitesInView = false;
    QElapsedTimer mCompleteSatellitesInViewTimer;
};


#endif //NMEAPARSER_H