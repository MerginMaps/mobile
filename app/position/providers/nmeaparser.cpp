/***************************************************************************
*                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 2 of the License, or     *
 *   (at your option) any later version.                                   *
 *                                                                         *
 ***************************************************************************/

#include "nmeaparser.h"

#include <QBuffer>

NmeaParser::NmeaParser() : QgsNmeaConnection( new QBuffer() )
{
}

QgsGpsInformation NmeaParser::parseNmeaString( const QString &nmeaString )
{
  // Devices can split a sentence across several chunks (e.g. the "\r\n" terminator arrives separately),
  // so keep the unprocessed rest from previous calls and only append the new data
  mStringBuffer.append( nmeaString );

  // Guard against unbounded growth if the stream never contains a sentence terminator
  if ( mStringBuffer.size() > MAX_BUFFER_SIZE )
  {
    mStringBuffer = mStringBuffer.right( MAX_BUFFER_SIZE );
  }

  while ( true )
  {
    // processStringBuffer() treats "\r\n" at index 0 as not found and stops, so drop leading line breaks first
    int leadingBreaks = 0;
    while ( leadingBreaks < mStringBuffer.size() && ( mStringBuffer.at( leadingBreaks ) == QLatin1Char( '\r' ) || mStringBuffer.at( leadingBreaks ) == QLatin1Char( '\n' ) ) )
    {
      ++leadingBreaks;
    }
    mStringBuffer.remove( 0, leadingBreaks );

    processStringBuffer();

    // processing stops early when a processed sentence is followed by an empty line, continue in that case
    if ( !mStringBuffer.startsWith( QLatin1String( "\r\n" ) ) )
    {
      break;
    }
  }

  return mLastGPSInformation;
}