/***************************************************************************
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 2 of the License, or     *
 *   (at your option) any later version.                                   *
 *                                                                         *
 ***************************************************************************/

#ifndef TESTPOSITION_H
#define TESTPOSITION_H

#include <QtTest>

#include "mmconfig.h"
#include "position/positionkit.h"
#include "trackingtypes.h"

class DesktopTrackingProvider;

class TestPosition: public QObject
{
    Q_OBJECT

  public:
    explicit TestPosition( PositionKit *kit, QObject *parent = nullptr );

  private slots:
    void init(); // will be called before each testfunction is executed.
    void cleanup() {} // will be called after every testfunction.

    void simulatedPosition();

#if WITH_BLUETOOTH_PROVIDERS
    void testBluetoothProviderConnection();
    void testBluetoothProviderPosition();
#endif

    void testPositionProviderKeysInSettings();
    void testMapPosition();

    void testPositionTransformerAndroidPosition();
    void testPositionTransformerBluetoothPosition();
    void testPositionTransformerInternalAndroidPosition();
    void testPositionTransformerInternalIosPosition();
    void testPositionTransformerInternalDesktopPosition();
    void testPositionTransformerNetworkPosition();
    void testPositionTransformerSimulatedPosition();

#if WITH_TRIMBLE_PROVIDERS
    void testTrimbleMessageParser();
    void testTrimbleFrameResolver();
    void testTrimbleAntennaHeight();
#endif

    // position tracking v2: store and rules
    void testTrackingStoreSchema();
    void testTrackingStoreSessions();
    void testTrackingStorePositions();
    void testTrackingStoreOutbox();
    void testTrackingStoreRetention();
    void testTrackingRules();
    void testTrackingSharedPositions_data();
    void testTrackingSharedPositions();
    void testTrackingStoreMultiProcess();
    void testTrackingStorePerformance();

    // position tracking v2: desktop tracking provider
    void testDesktopTrackingProvider();

  private:
    //! Produces \a count positions one second apart, moving \a clockNow along
    static void stepProvider( DesktopTrackingProvider *provider, QDateTime &clockNow, int count );

    PositionKit *positionKit;
};

#endif // TESTPOSITION_H
