/***************************************************************************
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 2 of the License, or     *
 *   (at your option) any later version.                                   *
 *                                                                         *
 ***************************************************************************/

#include "testfeaturedraftcontroller.h"

#include <QtTest/QtTest>

#include "qgsproject.h"
#include "qgsvectorlayer.h"
#include "qgsvectorlayereditbuffer.h"
#include "qgslinestring.h"

#include "featuredraftcontroller.h"
#include "featuredraftutils.h"
#include "featuredraft.h"

namespace
{
  // Mergin project ids contain a slash
  const QString TEST_PROJECT_ID = QStringLiteral( "testNamespace/testDraftProject" );
  const QString OTHER_PROJECT_ID = QStringLiteral( "testNamespace/otherDraftProject" );

  QgsVectorLayer *addTestLayer()
  {
    QgsVectorLayer *layer = new QgsVectorLayer(
      QStringLiteral( "Point?field=fldtxt:string&field=fldint:integer" ),
      QStringLiteral( "layer" ),
      QStringLiteral( "memory" )
    );
    QgsProject::instance()->addMapLayer( layer );
    return layer;
  }

  QgsVectorLayer *addTestLineLayer()
  {
    QgsVectorLayer *layer = new QgsVectorLayer(
      QStringLiteral( "LineString?field=fldtxt:string&field=fldint:integer" ),
      QStringLiteral( "lineLayer" ),
      QStringLiteral( "memory" )
    );
    QgsProject::instance()->addMapLayer( layer );
    return layer;
  }

  QgsFeatureId addTestFeature( QgsVectorLayer *layer, const QString &txt, int number )
  {
    QgsFeature f( layer->fields() );
    f.setAttribute( QStringLiteral( "fldtxt" ), txt );
    f.setAttribute( QStringLiteral( "fldint" ), number );

    QgsFeatureList features { f };
    layer->dataProvider()->addFeatures( features );
    return features.first().id();
  }
}

void TestFeatureDraftController::init()
{
  FeatureDraftUtils::clearDraft( TEST_PROJECT_ID );
  FeatureDraftUtils::clearDraft( OTHER_PROJECT_ID );
}

void TestFeatureDraftController::cleanup()
{
  FeatureDraftUtils::clearDraft( TEST_PROJECT_ID );
  FeatureDraftUtils::clearDraft( OTHER_PROJECT_ID );
  QgsProject::instance()->clear();
}

void TestFeatureDraftController::validNewFeatureGeometryDraftDetected()
{
  QgsVectorLayer *layer = addTestLayer();

  FeatureDraft draft;
  draft.layerId = layer->id();
  draft.stage = FeatureDraftStage::DraftStage::GeometryCapture;
  draft.timestamp = QDateTime::currentDateTimeUtc();
  draft.geometry = QgsGeometry::fromWkt( QStringLiteral( "Point (1 2)" ) );
  FeatureDraftUtils::saveDraft( TEST_PROJECT_ID, draft );

  FeatureDraftController controller;
  controller.checkForDraft( TEST_PROJECT_ID, QgsProject::instance() );

  QVERIFY( controller.hasDraft() );
  QCOMPARE( controller.draftStage(), FeatureDraftController::DraftStage::GeometryCapture );
  QVERIFY( !controller.draftIsExistingFeature() );
  QCOMPARE( controller.draftLayer(), layer );
  QVERIFY( controller.draftFeatureTitle().isEmpty() );

  const FeatureLayerPair pair = controller.applyDraft();
  QVERIFY( pair.isValid() );
}

void TestFeatureDraftController::singleVertexLineGeometryDraftResumesValid()
{
  QgsVectorLayer *layer = addTestLineLayer();

  // mimic RecordingMapTool: an empty QgsLineString with exactly one vertex placed so far
  QgsLineString *line = new QgsLineString();
  line->addVertex( QgsPoint( 1, 2 ) );
  QgsGeometry oneVertexLine( line );

  FeatureDraft draft;
  draft.layerId = layer->id();
  draft.stage = FeatureDraftStage::DraftStage::GeometryCapture;
  draft.timestamp = QDateTime::currentDateTimeUtc();
  draft.geometry = oneVertexLine;
  FeatureDraftUtils::saveDraft( TEST_PROJECT_ID, draft );

  FeatureDraftController controller;
  controller.checkForDraft( TEST_PROJECT_ID, QgsProject::instance() );
  QVERIFY( controller.hasDraft() );

  const FeatureLayerPair pair = controller.applyDraft();
  QVERIFY( pair.isValid() );
}

void TestFeatureDraftController::validExistingFeatureAttributeDraftDetected()
{
  QgsVectorLayer *layer = addTestLayer();
  const QgsFeatureId featureId = addTestFeature( layer, QStringLiteral( "one" ), 1 );

  FeatureDraft draft;
  draft.layerId = layer->id();
  draft.stage = FeatureDraftStage::DraftStage::AttributeForm;
  draft.timestamp = QDateTime::currentDateTimeUtc();
  draft.featureId = featureId;
  draft.attributes.append( { QStringLiteral( "fldtxt" ), QStringLiteral( "string" ), QStringLiteral( "two" ) } );
  FeatureDraftUtils::saveDraft( TEST_PROJECT_ID, draft );

  FeatureDraftController controller;
  controller.checkForDraft( TEST_PROJECT_ID, QgsProject::instance() );

  QVERIFY( controller.hasDraft() );
  QCOMPARE( controller.draftStage(), FeatureDraftController::DraftStage::AttributeForm );
  QVERIFY( controller.draftIsExistingFeature() );
}

void TestFeatureDraftController::expiredDraftIgnoredAndCleared()
{
  QgsVectorLayer *layer = addTestLayer();

  FeatureDraft draft;
  draft.layerId = layer->id();
  draft.stage = FeatureDraftStage::DraftStage::GeometryCapture;
  draft.timestamp = QDateTime::currentDateTimeUtc().addDays( -11 ); // older than the 10-day guard
  draft.geometry = QgsGeometry::fromWkt( QStringLiteral( "Point (1 2)" ) );
  FeatureDraftUtils::saveDraft( TEST_PROJECT_ID, draft );

  FeatureDraftController controller;
  controller.checkForDraft( TEST_PROJECT_ID, QgsProject::instance() );

  QVERIFY( !controller.hasDraft() );
  QVERIFY( FeatureDraftUtils::loadDraft( TEST_PROJECT_ID ).isEmpty() );
}

void TestFeatureDraftController::draftWithRemovedFieldIgnored()
{
  QgsVectorLayer *layer = addTestLayer();

  FeatureDraft draft;
  draft.layerId = layer->id();
  draft.stage = FeatureDraftStage::DraftStage::AttributeForm;
  draft.timestamp = QDateTime::currentDateTimeUtc();
  draft.geometry = QgsGeometry::fromWkt( QStringLiteral( "Point (1 2)" ) );
  draft.attributes.append( { QStringLiteral( "doesNotExist" ), QStringLiteral( "string" ), QStringLiteral( "value" ) } );
  FeatureDraftUtils::saveDraft( TEST_PROJECT_ID, draft );

  FeatureDraftController controller;
  controller.checkForDraft( TEST_PROJECT_ID, QgsProject::instance() );

  QVERIFY( !controller.hasDraft() );
}

void TestFeatureDraftController::draftWithChangedFieldTypeIgnored()
{
  QgsVectorLayer *layer = addTestLayer();

  FeatureDraft draft;
  draft.layerId = layer->id();
  draft.stage = FeatureDraftStage::DraftStage::AttributeForm;
  draft.timestamp = QDateTime::currentDateTimeUtc();
  draft.geometry = QgsGeometry::fromWkt( QStringLiteral( "Point (1 2)" ) );
  // fldint is actually an "integer" field - a mismatched recorded type means the schema changed since
  draft.attributes.append( { QStringLiteral( "fldint" ), QStringLiteral( "string" ), QStringLiteral( "1" ) } );
  FeatureDraftUtils::saveDraft( TEST_PROJECT_ID, draft );

  FeatureDraftController controller;
  controller.checkForDraft( TEST_PROJECT_ID, QgsProject::instance() );

  QVERIFY( !controller.hasDraft() );
}

void TestFeatureDraftController::existingFeatureDraftRequiresLiveFeature()
{
  QgsVectorLayer *layer = addTestLayer();

  FeatureDraft draft;
  draft.layerId = layer->id();
  draft.stage = FeatureDraftStage::DraftStage::AttributeForm;
  draft.timestamp = QDateTime::currentDateTimeUtc();
  draft.featureId = 999999; // no such feature was ever added to the layer
  FeatureDraftUtils::saveDraft( TEST_PROJECT_ID, draft );

  FeatureDraftController controller;
  controller.checkForDraft( TEST_PROJECT_ID, QgsProject::instance() );

  QVERIFY( !controller.hasDraft() );
}

void TestFeatureDraftController::applyDraftAppliesGeometryAndAttributesButKeepsStorage()
{
  QgsVectorLayer *layer = addTestLayer();

  FeatureDraft draft;
  draft.layerId = layer->id();
  draft.stage = FeatureDraftStage::DraftStage::AttributeForm;
  draft.timestamp = QDateTime::currentDateTimeUtc();
  draft.geometry = QgsGeometry::fromWkt( QStringLiteral( "Point (1 2)" ) );
  draft.attributes.append( { QStringLiteral( "fldtxt" ), QStringLiteral( "string" ), QStringLiteral( "resumed" ) } );
  FeatureDraftUtils::saveDraft( TEST_PROJECT_ID, draft );

  FeatureDraftController controller;
  controller.checkForDraft( TEST_PROJECT_ID, QgsProject::instance() );
  QVERIFY( controller.hasDraft() );

  const FeatureLayerPair pair = controller.applyDraft();

  QCOMPARE( pair.layer(), layer );
  QCOMPARE( pair.feature().attribute( QStringLiteral( "fldtxt" ) ).toString(), QStringLiteral( "resumed" ) );
  QVERIFY( pair.feature().geometry().asWkt().contains( QStringLiteral( "1 2" ) ) );

  // pending state is cleared, but the draft itself stays in storage until save/rollback clears it
  QVERIFY( !controller.hasDraft() );
  QVERIFY( !FeatureDraftUtils::loadDraft( TEST_PROJECT_ID ).isEmpty() );
}

void TestFeatureDraftController::discardDraftClearsStorage()
{
  QgsVectorLayer *layer = addTestLayer();

  FeatureDraft draft;
  draft.layerId = layer->id();
  draft.stage = FeatureDraftStage::DraftStage::GeometryCapture;
  draft.timestamp = QDateTime::currentDateTimeUtc();
  draft.geometry = QgsGeometry::fromWkt( QStringLiteral( "Point (1 2)" ) );
  FeatureDraftUtils::saveDraft( TEST_PROJECT_ID, draft );

  FeatureDraftController controller;
  controller.checkForDraft( TEST_PROJECT_ID, QgsProject::instance() );
  QVERIFY( controller.hasDraft() );

  controller.discardDraft();

  QVERIFY( !controller.hasDraft() );
  QVERIFY( FeatureDraftUtils::loadDraft( TEST_PROJECT_ID ).isEmpty() );
}

void TestFeatureDraftController::draftsAreStoredPerProject()
{
  QgsVectorLayer *layer = addTestLayer();

  FeatureDraft draft;
  draft.layerId = layer->id();
  draft.stage = FeatureDraftStage::DraftStage::GeometryCapture;
  draft.timestamp = QDateTime::currentDateTimeUtc();
  draft.geometry = QgsGeometry::fromWkt( QStringLiteral( "Point (1 2)" ) );
  FeatureDraftUtils::saveDraft( OTHER_PROJECT_ID, draft );

  FeatureDraftController controller;

  // a draft of a different project is not offered
  controller.checkForDraft( TEST_PROJECT_ID, QgsProject::instance() );
  QVERIFY( !controller.hasDraft() );

  // without an active project, nothing is offered and nothing is written
  controller.checkForDraft( QString(), QgsProject::instance() );
  QVERIFY( !controller.hasDraft() );
  controller.saveDraft( draft );
  QVERIFY( FeatureDraftUtils::loadDraft( QString() ).isEmpty() );

  // saveDraft() and clearDraft() use the project from checkForDraft()
  controller.checkForDraft( TEST_PROJECT_ID, QgsProject::instance() );
  controller.saveDraft( draft );
  QVERIFY( !FeatureDraftUtils::loadDraft( TEST_PROJECT_ID ).isEmpty() );

  controller.clearDraft();
  QVERIFY( FeatureDraftUtils::loadDraft( TEST_PROJECT_ID ).isEmpty() );
  QVERIFY( !FeatureDraftUtils::loadDraft( OTHER_PROJECT_ID ).isEmpty() );
}

void TestFeatureDraftController::newFeatureGeometryEditDraftKeepsAttributes()
{
  QgsVectorLayer *layer = addTestLayer();

  FeatureDraft draft;
  draft.layerId = layer->id();
  draft.stage = FeatureDraftStage::DraftStage::GeometryEdit;
  draft.timestamp = QDateTime::currentDateTimeUtc();
  draft.geometry = QgsGeometry::fromWkt( QStringLiteral( "Point (1 2)" ) );
  draft.attributes.append( { QStringLiteral( "fldtxt" ), QStringLiteral( "string" ), QStringLiteral( "typed in form" ) } );
  FeatureDraftUtils::saveDraft( TEST_PROJECT_ID, draft );

  // the stage survives storage
  QCOMPARE( FeatureDraftUtils::loadDraft( TEST_PROJECT_ID ).stage, FeatureDraftStage::DraftStage::GeometryEdit );

  FeatureDraftController controller;
  controller.checkForDraft( TEST_PROJECT_ID, QgsProject::instance() );
  QVERIFY( controller.hasDraft() );
  QCOMPARE( controller.draftStage(), FeatureDraftController::DraftStage::GeometryEdit );
  QVERIFY( !controller.draftIsExistingFeature() );

  const FeatureLayerPair pair = controller.applyDraft();

  QVERIFY( pair.isValid() );
  QCOMPARE( pair.feature().attribute( QStringLiteral( "fldtxt" ) ).toString(), QStringLiteral( "typed in form" ) );

  // the feature is in the edit buffer, so the map tool can edit its geometry
  QVERIFY( FID_IS_NEW( pair.feature().id() ) );
  QVERIFY( layer->editBuffer()->addedFeatures().contains( pair.feature().id() ) );

  layer->rollBack();
}

void TestFeatureDraftController::recheckDropsDraftOfDeletedFeature()
{
  QgsVectorLayer *layer = addTestLayer();
  const QgsFeatureId featureId = addTestFeature( layer, QStringLiteral( "one" ), 1 );

  FeatureDraft draft;
  draft.layerId = layer->id();
  draft.stage = FeatureDraftStage::DraftStage::AttributeForm;
  draft.timestamp = QDateTime::currentDateTimeUtc();
  draft.featureId = featureId;
  FeatureDraftUtils::saveDraft( TEST_PROJECT_ID, draft );

  FeatureDraftController controller;

  // nothing offered yet, e.g. an edit in progress, recheck must not offer it
  controller.recheckDraft();
  QVERIFY( !controller.hasDraft() );
  QVERIFY( !FeatureDraftUtils::loadDraft( TEST_PROJECT_ID ).isEmpty() );

  controller.checkForDraft( TEST_PROJECT_ID, QgsProject::instance() );
  QVERIFY( controller.hasDraft() );

  // feature still there, draft stays offered
  controller.recheckDraft();
  QVERIFY( controller.hasDraft() );

  // sync deleted the feature
  layer->dataProvider()->deleteFeatures( { featureId } );
  controller.recheckDraft();

  QVERIFY( !controller.hasDraft() );
  QVERIFY( FeatureDraftUtils::loadDraft( TEST_PROJECT_ID ).isEmpty() );
}

void TestFeatureDraftController::offeredDraftKeptUntilUserDecides()
{
  QgsVectorLayer *layer = addTestLayer();
  const QgsFeatureId featureId = addTestFeature( layer, QStringLiteral( "one" ), 1 );
  const QgsFeatureId otherFeatureId = addTestFeature( layer, QStringLiteral( "two" ), 2 );

  FeatureDraft draft;
  draft.layerId = layer->id();
  draft.stage = FeatureDraftStage::DraftStage::AttributeForm;
  draft.timestamp = QDateTime::currentDateTimeUtc();
  draft.featureId = featureId;
  draft.geometry = QgsGeometry::fromWkt( QStringLiteral( "Point (1 2)" ) );
  FeatureDraftUtils::saveDraft( TEST_PROJECT_ID, draft );

  FeatureDraftController controller;
  controller.checkForDraft( TEST_PROJECT_ID, QgsProject::instance() );
  QVERIFY( controller.hasDraft() );

  // editing, saving or cancelling another feature must not replace or remove the offered draft
  FeatureDraft otherDraft = draft;
  otherDraft.featureId = otherFeatureId;
  controller.saveDraft( otherDraft );
  QCOMPARE( FeatureDraftUtils::loadDraft( TEST_PROJECT_ID ).featureId, featureId );

  controller.clearDraft();
  QVERIFY( controller.hasDraft() );
  QCOMPARE( FeatureDraftUtils::loadDraft( TEST_PROJECT_ID ).featureId, featureId );

  // discard by the user removes it
  controller.discardDraft();
  QVERIFY( !controller.hasDraft() );
  QVERIFY( FeatureDraftUtils::loadDraft( TEST_PROJECT_ID ).isEmpty() );

  // once resumed, the edit session owns the draft again
  FeatureDraftUtils::saveDraft( TEST_PROJECT_ID, draft );
  controller.checkForDraft( TEST_PROJECT_ID, QgsProject::instance() );
  QVERIFY( controller.applyDraft().isValid() );

  controller.saveDraft( otherDraft );
  QCOMPARE( FeatureDraftUtils::loadDraft( TEST_PROJECT_ID ).featureId, otherFeatureId );

  controller.clearDraft();
  QVERIFY( FeatureDraftUtils::loadDraft( TEST_PROJECT_ID ).isEmpty() );

  layer->rollBack();
}

void TestFeatureDraftController::appliedDraftValuesKeepFieldTypes()
{
  QgsVectorLayer *layer = new QgsVectorLayer(
    QStringLiteral( "Point?field=flddate:date&field=fldint:integer" ),
    QStringLiteral( "layer" ),
    QStringLiteral( "memory" )
  );
  QgsProject::instance()->addMapLayer( layer );

  const QgsFields fields = layer->fields();

  FeatureDraft draft;
  draft.layerId = layer->id();
  draft.stage = FeatureDraftStage::DraftStage::AttributeForm;
  draft.timestamp = QDateTime::currentDateTimeUtc();
  draft.geometry = QgsGeometry::fromWkt( QStringLiteral( "Point (1 2)" ) );
  draft.attributes.append( { QStringLiteral( "flddate" ), fields.field( QStringLiteral( "flddate" ) ).typeName(), QDate( 2027, 1, 1 ) } );
  draft.attributes.append( { QStringLiteral( "fldint" ), fields.field( QStringLiteral( "fldint" ) ).typeName(), 5 } );
  FeatureDraftUtils::saveDraft( TEST_PROJECT_ID, draft );

  FeatureDraftController controller;
  controller.checkForDraft( TEST_PROJECT_ID, QgsProject::instance() );
  QVERIFY( controller.hasDraft() );

  // values come back from JSON as a string and a double, editors need the field types
  const FeatureLayerPair pair = controller.applyDraft();
  QVERIFY( pair.isValid() );

  const QVariant date = pair.feature().attribute( QStringLiteral( "flddate" ) );
  QCOMPARE( date.userType(), QMetaType::QDate );
  QCOMPARE( date.toDate(), QDate( 2027, 1, 1 ) );

  const QVariant number = pair.feature().attribute( QStringLiteral( "fldint" ) );
  QCOMPARE( number.userType(), QMetaType::Int );
  QCOMPARE( number.toInt(), 5 );
}
