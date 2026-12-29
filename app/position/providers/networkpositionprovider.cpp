/***************************************************************************
*                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 2 of the License, or     *
 *   (at your option) any later version.                                   *
 *                                                                         *
 ***************************************************************************/

#include "networkpositionprovider.h"
#include "coreutils.h"

#include <QApplication>
#include <QNetworkDatagram>
#include <qobject.h>

constexpr int ONE_SECOND_MS = 1000;

NetworkPositionProvider::NetworkPositionProvider( const QString &addr, const QString &name, PositionTransformer &positionTransformer, QObject *parent )
  : AbstractPositionProvider( addr, QStringLiteral( "external_ip" ), name, positionTransformer, parent ),
    mSecondsLeftToReconnect( ReconnectDelay::ShortDelay / ONE_SECOND_MS )
{
  const QStringList targetAddress = addr.split( QStringLiteral( ":" ) );
  mTargetAddress = targetAddress.at( 0 );
  mTargetPort = targetAddress.at( 1 ).toInt();

  mTcpSocket = std::make_unique<QTcpSocket>();
  mUdpSocket = std::make_unique<QUdpSocket>();

  connect( mTcpSocket.get(), &QTcpSocket::readyRead, this, &NetworkPositionProvider::positionUpdateReceived );
  connect( mUdpSocket.get(), &QUdpSocket::readyRead, this, &NetworkPositionProvider::positionUpdateReceived );

  connect( mTcpSocket.get(), &QTcpSocket::stateChanged, this, &NetworkPositionProvider::socketStateChanged );
  connect( mUdpSocket.get(), &QUdpSocket::stateChanged, this, &NetworkPositionProvider::socketStateChanged );

  mReconnectTimer.setSingleShot( false );
  mReconnectTimer.setInterval( ONE_SECOND_MS );
  connect( &mReconnectTimer, &QTimer::timeout, this, &NetworkPositionProvider::reconnectTimeout );
  mHeartBeatTimer.setSingleShot( true );
  connect( &mHeartBeatTimer, &QTimer::timeout, this, [this]
  {
    setState( tr( "No connection" ), State::NoConnection );
    startReconnectTimer();
    // let's also invalidate current position since we no longer have connection
    emit positionChanged( GeoPosition::empty() );
  } );

  NetworkPositionProvider::startUpdates();
}

void NetworkPositionProvider::startUpdates()
{
  // NOTE: QHostAddress doesn't support hostname lookup (QHostInfo does)
  mTcpSocket->connectToHost( mTargetAddress, mTargetPort );
  mUdpSocket->bind( QHostAddress::LocalHost, mTargetPort );
  mHeartBeatTimer.start( ReconnectDelay::ExtraLongDelay );
}

void NetworkPositionProvider::stopUpdates()
{
  if ( mTcpSocket->state() != QAbstractSocket::UnconnectedState && mTcpSocket->state() != QAbstractSocket::ClosingState )
  {
    mTcpSocket->disconnectFromHost();
  }
  if ( mUdpSocket->state() != QAbstractSocket::UnconnectedState && mUdpSocket->state() != QAbstractSocket::ClosingState )
  {
    mUdpSocket->disconnectFromHost();
  }
}

NetworkPositionProvider::~NetworkPositionProvider()
{
  NetworkPositionProvider::closeProvider();
}

void NetworkPositionProvider::closeProvider()
{
  mHeartBeatTimer.stop();
  mReconnectTimer.stop();

  if ( mTcpSocket )
  {
    mTcpSocket->disconnect();
    mTcpSocket->abort();
  }
  if ( mUdpSocket )
  {
    mUdpSocket->disconnect();
    mUdpSocket->abort();
  }
}

void NetworkPositionProvider::positionUpdateReceived()
{
  QAbstractSocket *socket = dynamic_cast<QAbstractSocket *>( sender() );

  // if udp is not connected to the host yet, connect
  // this approach will let us use QIODevice functions for both sockets
  if ( socket->socketType() == QAbstractSocket::UdpSocket && mUdpSocket->state() != QAbstractSocket::ConnectedState )
  {
    mHeartBeatTimer.stop();

    // if by any chance we showed wrong message in the status like "no connection", fix it here
    // we know the connection is working because we just received data from the device
    setState( tr( "Connected" ), State::Connected );

    QHostAddress peerAddress;
    int peerPort;
    // process the incoming data as it will break the signal emitting if unprocessed
    while ( mUdpSocket->hasPendingDatagrams() )
    {
      QNetworkDatagram datagram = mUdpSocket->receiveDatagram();
      peerAddress = datagram.senderAddress();
      peerPort = datagram.senderPort();
      const QByteArray rawNmeaData = datagram.data();
      const QString nmeaData( rawNmeaData );
      CoreUtils::log( QStringLiteral( "Network provider" ), QStringLiteral( "Received NMEA message: %1" ).arg( nmeaData ) );
      const QgsGpsInformation gpsInfo = mNmeaParser.parseNmeaString( nmeaData );
      GeoPosition transformedPosition = mPositionTransformer->processNetworkPosition( GeoPosition::fromQgsGpsInformation( gpsInfo ) );
      CoreUtils::log( QStringLiteral( "Network provider" ), QStringLiteral( "Sattelites visible: %1" ).arg( QString::number( transformedPosition.satellitesVisible ) ) );
      CoreUtils::log( QStringLiteral( "Network provider" ), QStringLiteral( "Sattelites used: %1" ).arg( QString::number( transformedPosition.satellitesUsed ) ) );

      emit positionChanged( transformedPosition );
    }

    // "connect" to peer if we are not already connecting
    if ( mUdpSocket->state() != QAbstractSocket::ConnectedState && mUdpSocket->state() != QAbstractSocket::ConnectingState )
    {
      mUdpSocket->connectToHost( peerAddress.toString(), peerPort );
    }

    // restart silence timer
    mHeartBeatTimer.start();
    return;
  }

  // restart the silence timer, we just received data
  mHeartBeatTimer.start();

  const QByteArray rawNmeaData = socket->readAll();

  if ( rawNmeaData.isEmpty() )
  {
    return;
  }

  // if by any chance we showed wrong message in the status like "no connection", fix it here
  // we know the connection is working because we just received data from the device
  setState( tr( "Connected" ), State::Connected );

  const QString nmeaData( rawNmeaData );
  CoreUtils::log( QStringLiteral( "Network provider" ), QStringLiteral( "Received NMEA message: %1" ).arg( nmeaData ) );
  const QgsGpsInformation gpsInfo = mNmeaParser.parseNmeaString( nmeaData );
  GeoPosition transformedPosition = mPositionTransformer->processNetworkPosition( GeoPosition::fromQgsGpsInformation( gpsInfo ) );
  CoreUtils::log( QStringLiteral( "Network provider" ), QStringLiteral( "Sattelites visible: %1" ).arg( QString::number( transformedPosition.satellitesVisible ) ) );
  CoreUtils::log( QStringLiteral( "Network provider" ), QStringLiteral( "Sattelites used: %1" ).arg( QString::number( transformedPosition.satellitesUsed ) ) );

  emit positionChanged( transformedPosition );
}

void NetworkPositionProvider::socketStateChanged( const QAbstractSocket::SocketState state )
{
  const QAbstractSocket *socket = dynamic_cast<QAbstractSocket *>( sender() );

  if ( state == QAbstractSocket::ConnectingState || state == QAbstractSocket::HostLookupState )
  {
    setState( tr( "Connecting to %1" ).arg( mProviderName ), State::Connecting );
  }
  // Only with TCP we can be sure in ConnectedState that we are connected, with UDP we wait until the first datagram arrives
  else if ( state == QAbstractSocket::ConnectedState  && socket->socketType() == QAbstractSocket::TcpSocket )
  {
    setState( tr( "Connected" ), State::Connected );
  }
  else if ( state == QAbstractSocket::UnconnectedState )
  {
    const bool isUdpSocketListening = mUdpSocket->state() == QAbstractSocket::ConnectedState || mUdpSocket->state() == QAbstractSocket::BoundState || mHeartBeatTimer.isActive();
    const bool isTcpSocketAndUdpNotListening = socket->socketType() == QAbstractSocket::TcpSocket && !isUdpSocketListening && QApplication::applicationState() == Qt::ApplicationActive;
    const bool isUdpSocket = socket->socketType() == QAbstractSocket::UdpSocket && QApplication::applicationState() == Qt::ApplicationActive;
    if ( isTcpSocketAndUdpNotListening || isUdpSocket )
    {
      setState( tr( "No connection" ), State::NoConnection );
      startReconnectTimer();
      // let's also invalidate current position since we no longer have connection
      emit positionChanged( GeoPosition::empty() );
    }
  }
}

void NetworkPositionProvider::reconnectTimeout()
{
  if ( mSecondsLeftToReconnect <= 1 )
  {
    reconnect();
  }
  else
  {
    mSecondsLeftToReconnect--;
    setState( tr( "No connection, reconnecting in (%1)" ).arg( mSecondsLeftToReconnect ), State::WaitingToReconnect );
    mReconnectTimer.start();
  }
}

void NetworkPositionProvider::reconnect()
{
  mReconnectTimer.stop();

  setState( tr( "Reconnecting" ), State::Connecting );

  stopUpdates();
  mReconnectTimer.stop();

  startUpdates();
}

void NetworkPositionProvider::startReconnectTimer()
{
  mSecondsLeftToReconnect = mReconnectDelay / ONE_SECOND_MS;
  setState( tr( "No connection, reconnecting in (%1)" ).arg( mSecondsLeftToReconnect ), State::WaitingToReconnect );

  mReconnectTimer.start();

  // first time do reconnect in short time, then each other in long time
  if ( mReconnectDelay == NetworkPositionProvider::ShortDelay )
  {
    mReconnectDelay = NetworkPositionProvider::LongDelay;
  }
}
