/***************************************************************************
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 2 of the License, or     *
 *   (at your option) any later version.                                   *
 *                                                                         *
 ***************************************************************************/

#ifndef TESTUTILSFUNCTIONS_H
#define TESTUTILSFUNCTIONS_H

#include <QObject>
#include "inpututils.h"

class TestUtilsFunctions: public QObject
{
    Q_OBJECT
  public:
    TestUtilsFunctions( InputUtils *utils );
    ~TestUtilsFunctions() = default;

  private slots:
    void testFormatDuration();
    void dump_screen_info();
    void screenUnitsToMeters();
    void transformedPointXY();
    void transformedPoint();
    void formatPoint();
    void testHtmlLink();
    void formatDistance();
    void loadIcon();
    void fileExists();
    void loadQmlComponent();
    void getRelativePath();
    void resolvePhotoPath();
    void resolveTargetDir();
    void testExtractPointFromFeature();
    void testStakeoutPathExtent();
    void testWhereToPanWhenIdentifying();
    void testDrawerCompensatedExtent();
    void testDistanceBetweenGpsAndFeature();
    void testAngleBetweenGpsAndFeature();
    void testDistanceBetweenGpsAndFeatureWithEllipsoid();
    void testAngleBetweenGpsAndFeatureWithEllipsoid();
    void testIsPointLayerFeature();
    void testMapPointToGps();
    void testEquals();
    void testGeometryIcons();
    void testCreateGeometryForLayer();
    void testInvalidGeometryWarning();
    void testAttribution();
    void testParsePositionUpdates();
    void testFormatDistanceInProjectUnit();
    void testFormatAreaInProjectUnit();
    void testIsValidEmail();
    void testSanitizePath();
    void testUniqueString();
    void testLayerHasGeometry();
    void testLayerVisible();
    void testIsPositionTrackingLayer();
    void testMapLayerFromName();
    void testIsValidUrl();
    void testParentLocale();
    void testTranslationFilePath_data();
    void testTranslationFilePath();
    void testTranslationFilePathWithoutEnglish();
    void testTranslationFromResources();
    void testMapRotation();
    void testSetExtentToGeomRotated();
    void testMapSettingsTransform();
    void testMapCanvasRotate();
    void testMapCanvasRotationRenderRest();
    void testMapCanvasRotationBreak();
    void testCompassUserOrientation();
    void testCompassSmoothing();
    void testCompassNormalizedDirection();
    void testCompassAzimuthFromRotation();
    void testExternalProviderBrand();
    void testExternalProviderBrandHasNoPersonalData();
    void testExternalConnectionType();

  private:
    void testFormatDuration( const QDateTime &t0, qint64 diffSecs, const QString &expectedResult );

    InputUtils *mUtils;
};

#endif // TESTUTILSFUNCTIONS_H
