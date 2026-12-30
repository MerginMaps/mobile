/***************************************************************************
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 2 of the License, or     *
 *   (at your option) any later version.                                   *
 *                                                                         *
 ***************************************************************************/

#include "testattributecontroller.h"

#include <QObject>
#include <QApplication>
#include <QScreen>
#include <memory>

#include "testutils.h"

#include "qgsapplication.h"
#include "qgsvectorlayer.h"
#include "qgsproject.h"
#include "qgsdefaultvalue.h"
#include "qgsrelationmanager.h"

#include "attributecontroller.h"
#include "attributetabproxymodel.h"
#include "attributetabmodel.h"
#include "attributeformproxymodel.h"
#include "attributeformmodel.h"
#include "imageutils.h"
#include "inpututils.h"
#include "qgsvariantutils.h"

void TestAttributeController::init()
{
}

void TestAttributeController::cleanup()
{
}

void TestAttributeController::noFields()
{
  std::unique_ptr<QgsVectorLayer> layer(
    new QgsVectorLayer( QStringLiteral( "Point" ),
                        QStringLiteral( "layer" ),
                        QStringLiteral( "memory" )
                      )
  );

  QVERIFY( layer && layer->isValid() );
  QgsFeature f1( layer->dataProvider()->fields(), 1 );
  layer->dataProvider()->addFeatures( QgsFeatureList() << f1 );


  AttributeController controller;
  FeatureLayerPair pair( f1, layer.get() );
  controller.setFeatureLayerPair( pair );

  // we do not have tabs
  QVERIFY( !controller.hasTabs() );
  const TabItem *item2 = controller.tabItem( 1 );
  QVERIFY( !item2 );

  // we always have one tabs
  const TabItem *tabItem = controller.tabItem( 0 );
  Q_ASSERT( tabItem );
  QCOMPARE( tabItem->tabIndex(), 0 );
  QCOMPARE( tabItem->name(), "AutoLayoutRoot" );
  QCOMPARE( tabItem->isVisible(), false );

  // but there are no fields!
  const QVector<QUuid> formItems = tabItem->formItems();
  QCOMPARE( formItems.size(), 0 );
}

void TestAttributeController::twoFieldsAutoLayout()
{
  std::unique_ptr<QgsVectorLayer> layer(
    new QgsVectorLayer( QStringLiteral( "Point?field=fldtxt:string&field=fldint:integer" ),
                        QStringLiteral( "layer" ),
                        QStringLiteral( "memory" )
                      )
  );

  QVERIFY( layer && layer->isValid() );
  QgsFeature f1( layer->dataProvider()->fields(), 1 );
  f1.setAttribute( QStringLiteral( "fldtxt" ), "one" );
  f1.setAttribute( QStringLiteral( "fldint" ), 1 );
  layer->dataProvider()->addFeatures( QgsFeatureList() << f1 );


  AttributeController controller;
  FeatureLayerPair pair( f1, layer.get() );
  controller.setFeatureLayerPair( pair );

  // we do not have tabs
  QVERIFY( !controller.hasTabs() );

  const TabItem *tabItem = controller.tabItem( 0 );
  Q_ASSERT( tabItem );
  QCOMPARE( tabItem->tabIndex(), 0 );
  QCOMPARE( tabItem->name(), "AutoLayoutRoot" );
  QCOMPARE( tabItem->isVisible(), true );
  Q_ASSERT( controller.attributeTabProxyModel() );

  const QVector<QUuid> formItems = tabItem->formItems();
  QCOMPARE( formItems.size(), 2 );
  Q_ASSERT( controller.attributeFormProxyModelForTab( 0 ) );

  const FormItem *item1 = controller.formItem( formItems.at( 0 ) );
  QCOMPARE( item1->name(), "fldtxt" );
  QCOMPARE( controller.formValue( item1->fieldIndex() ), "one" );
  QCOMPARE( item1->isVisible(), true );

  const FormItem *item2 = controller.formItem( formItems.at( 1 ) );
  QCOMPARE( item2->name(), "fldint" );
  QCOMPARE( controller.formValue( item2->fieldIndex() ), 1 );
  QCOMPARE( item2->isVisible(), true );
}

void TestAttributeController::twoTabsDragAndDropLayout()
{
  QString dataDir = TestUtils::testDataDir();
  QString planesVectorFile = dataDir + "/planes/points.shp";
  QString qmlStyle = dataDir + "/planes/SimpleTabsForPlanesLayer.qml";
  std::unique_ptr<QgsVectorLayer> layer(
    new QgsVectorLayer( planesVectorFile )
  );
  QVERIFY( layer && layer->isValid() );
  QCOMPARE( layer->featureCount(), 17 );

  bool res;
  layer->loadNamedStyle( qmlStyle, res,  false );
  QVERIFY( res );

  QgsFeature f1 = layer->getFeature( 0 );
  QVERIFY( f1.isValid() );

  AttributeController controller;
  FeatureLayerPair pair( f1, layer.get() );
  controller.setFeatureLayerPair( pair );

  // we do have tabs
  QVERIFY( controller.hasTabs() );

  // first tab
  {
    const TabItem *tabItem = controller.tabItem( 0 );
    Q_ASSERT( tabItem );
    QCOMPARE( tabItem->tabIndex(), 0 );
    QCOMPARE( tabItem->name(), "General" );
    QCOMPARE( tabItem->isVisible(), true );
    Q_ASSERT( controller.attributeTabProxyModel() );

    const QVector<QUuid> formItems = tabItem->formItems();
    QCOMPARE( formItems.size(), 3 );
    Q_ASSERT( controller.attributeFormProxyModelForTab( 0 ) );

    const FormItem *item1 = controller.formItem( formItems.at( 0 ) );
    QCOMPARE( item1->name(), "Class" );
    QCOMPARE( controller.formValue( item1->fieldIndex() ), "Jet" );
    QCOMPARE( item1->isVisible(), true );

    const FormItem *item2 = controller.formItem( formItems.at( 1 ) );
    QCOMPARE( item2->name(), "Heading" );
    QCOMPARE( controller.formValue( item2->fieldIndex() ), 90 );
    QCOMPARE( item2->isVisible(), true );

    const FormItem *item3 = controller.formItem( formItems.at( 2 ) );
    QCOMPARE( item3->name(), "Importance" );
    QCOMPARE( controller.formValue( item3->fieldIndex() ), 3 );
    QCOMPARE( item3->isVisible(), true );
  }

  // second  tab
  {
    const TabItem *tabItem = controller.tabItem( 1 );
    Q_ASSERT( tabItem );
    QCOMPARE( tabItem->tabIndex(), 1 );
    QCOMPARE( tabItem->name(), "People" );
    QCOMPARE( tabItem->isVisible(), true );
    Q_ASSERT( controller.attributeTabProxyModel() );

    const QVector<QUuid> formItems = tabItem->formItems();
    QCOMPARE( formItems.size(), 3 );
    Q_ASSERT( controller.attributeFormProxyModelForTab( 1 ) );

    const FormItem *item1 = controller.formItem( formItems.at( 0 ) );
    QCOMPARE( item1->name(), "Pilots" );
    QCOMPARE( controller.formValue( item1->fieldIndex() ), 2 );
    QCOMPARE( item1->isVisible(), true );

    const FormItem *item2 = controller.formItem( formItems.at( 1 ) );
    QCOMPARE( item2->name(), "Cabin Crew" );
    QCOMPARE( controller.formValue( item2->fieldIndex() ), 0 );
    QCOMPARE( item2->isVisible(), true );

    const FormItem *item3 = controller.formItem( formItems.at( 2 ) );
    QCOMPARE( item3->name(), "Staff" );
    QCOMPARE( controller.formValue( item3->fieldIndex() ), 2 );
    QCOMPARE( item3->isVisible(), true );
  }

  // now change to different feature
  QgsFeature f2 = layer->getFeature( 10 );
  QVERIFY( f2.isValid() );
  FeatureLayerPair pair2( f2, layer.get() );
  controller.setFeatureLayerPair( pair2 );

  // check if the data changed
  {
    const TabItem *tabItem = controller.tabItem( 1 );
    Q_ASSERT( tabItem );
    QCOMPARE( tabItem->tabIndex(), 1 );
    QCOMPARE( tabItem->name(), "People" );
    QCOMPARE( tabItem->isVisible(), true );
    Q_ASSERT( controller.attributeTabProxyModel() );

    const QVector<QUuid> formItems = tabItem->formItems();
    QCOMPARE( formItems.size(), 3 );
    Q_ASSERT( controller.attributeFormProxyModelForTab( 1 ) );

    const FormItem *item1 = controller.formItem( formItems.at( 0 ) );
    QCOMPARE( item1->name(), "Pilots" );
    QCOMPARE( controller.formValue( item1->fieldIndex() ), 1 );
    QCOMPARE( item1->isVisible(), true );

    const FormItem *item2 = controller.formItem( formItems.at( 1 ) );
    QCOMPARE( item2->name(), "Cabin Crew" );
    QCOMPARE( controller.formValue( item2->fieldIndex() ), 1 );
    QCOMPARE( item2->isVisible(), true );

    const FormItem *item3 = controller.formItem( formItems.at( 2 ) );
    QCOMPARE( item3->name(), "Staff" );
    QCOMPARE( controller.formValue( item3->fieldIndex() ), 2 );
    QCOMPARE( item3->isVisible(), true );
  }
}

void TestAttributeController::twoGroupsDragAndDropLayout()
{
  QString dataDir = TestUtils::testDataDir();
  QString planesVectorFile = dataDir + "/planes/points.shp";
  QString qmlStyle = dataDir + "/planes/SimpleGroupsForPlanesLayer.qml";
  std::unique_ptr<QgsVectorLayer> layer(
    new QgsVectorLayer( planesVectorFile )
  );
  QVERIFY( layer && layer->isValid() );
  QCOMPARE( layer->featureCount(), 17 );

  bool res;
  layer->loadNamedStyle( qmlStyle, res,  false );
  QVERIFY( res );

  QgsFeature f1 = layer->getFeature( 0 );
  QVERIFY( f1.isValid() );

  AttributeController controller;
  FeatureLayerPair pair( f1, layer.get() );
  controller.setFeatureLayerPair( pair );

  // we dont have tabs, only groups
  QVERIFY( !controller.hasTabs() );
  // Has single default tab
  QVERIFY( controller.tabCount() == 1 );
  const TabItem *tabItem = controller.tabItem( 0 );
  QVERIFY( tabItem );
  QVERIFY( tabItem->name().isEmpty() );

  QSet<QString> groupNames;
  const QVector<QUuid> formItems = tabItem->formItems();
  for ( const QUuid &itemId : formItems )
  {
    const FormItem *item = controller.formItem( itemId );
    QVERIFY( item );
    groupNames.insert( item->groupName() );
  }
  QCOMPARE( groupNames.size(), 2 );
}

void TestAttributeController::tabsAndFieldsMixed()
{
  QString dataDir = TestUtils::testDataDir();
  QString planesVectorFile = dataDir + "/planes/points.shp";
  QString qmlStyle = dataDir + "/planes/MixedTabsFieldsForPlanesLayer.qml";
  std::unique_ptr<QgsVectorLayer> layer(
    new QgsVectorLayer( planesVectorFile )
  );
  QVERIFY( layer && layer->isValid() );
  QCOMPARE( layer->featureCount(), 17 );

  bool res;
  layer->loadNamedStyle( qmlStyle, res,  false );
  QVERIFY( res );

  QgsFeature f1 = layer->getFeature( 0 );
  QVERIFY( f1.isValid() );

  AttributeController controller;
  FeatureLayerPair pair( f1, layer.get() );
  controller.setFeatureLayerPair( pair );

  // Mixed tabs and fields => tabs are ignored
  QVERIFY( !controller.hasTabs() );
  // Has single default tab
  QVERIFY( controller.tabCount() == 1 );

  const TabItem *tabItem = controller.tabItem( 0 );
  Q_ASSERT( tabItem );
  QCOMPARE( tabItem->tabIndex(), 0 );
  QCOMPARE( tabItem->name(), "" );
  QCOMPARE( tabItem->isVisible(), true );
  const QVector<QUuid> formItems = tabItem->formItems();
  QCOMPARE( formItems.size(), 6 );
}

void TestAttributeController::testValidationMessages()
{
  QString projectDir = TestUtils::testDataDir() + "/planes";
  QString projectName = "quickapp_project.qgs";

  QVERIFY( QgsProject::instance()->read( projectDir + "/" + projectName ) );

  QgsMapLayer *sectorL = QgsProject::instance()->mapLayersByName( QStringLiteral( "FlySector" ) ).at( 0 );
  QgsVectorLayer *flySectorLayer = static_cast<QgsVectorLayer *>( sectorL );

  QVERIFY( flySectorLayer && flySectorLayer->isValid() );

  QgsFeature feat( flySectorLayer->dataProvider()->fields() );
  feat.setValid( true ); // empty feature is by default invalid
  FeatureLayerPair pair( feat, flySectorLayer );

  AttributeController controller;
  controller.setFeatureLayerPair( pair );

  /* Attributes:
   *  - fid
   *  - Name(txt)           Not NULL - SOFT
   *  - Size(real)          Not NULL - HARD <0; 10000>
   *  - SectorId(int)       Unique - SOFT <-100; 1000>
   *  - Occupied(bool)      Expression, must be TRUE - HARD
   *  - DateTime(datetime)  Not NULL - HARD
   *  - LastEdit(date)      Not NULL - HARD (custom date format)
   *  - Hash(big int)       Unique - HARD
   *  - Code(txt)           Length limit 5
   */

  // there are HARD constraints, so controller should already have validation errors
  QCOMPARE( controller.hasValidationErrors(), true );

  const TabItem *tab = controller.tabItem( 0 );
  const QVector<QUuid> items = tab->formItems();
  QCOMPARE( items.size(), 9 );

  struct testunit
  {
    QUuid id;
    QVariant value;
    QString expectedValidationMessage;
    FieldValidator::ValidationStatus expectedValidationStatus;
  };

  QList<testunit> testunits
  {
    // Attribute - Name Not NULL - SOFT
    { items.at( 1 ), QVariant(), FieldValidator::softNotNullFailed(), FieldValidator::Warning  },
    { items.at( 1 ), QStringLiteral( "A" ), "", FieldValidator::Valid },
    { items.at( 1 ), QVariant( QString() ), FieldValidator::softNotNullFailed(), FieldValidator::Warning },
    { items.at( 1 ), "abcsd fsdkajf nsa ", "", FieldValidator::Valid },

    // Attribute - Size Not NULL - HARD <0; 10000>
    { items.at( 2 ), QVariant(), FieldValidator::hardNotNullFailed(), FieldValidator::Error },
    { items.at( 2 ), "1", "", FieldValidator::Valid },
    { items.at( 2 ), "1a", FieldValidator::numberInvalid(), FieldValidator::Error },
    { items.at( 2 ), "10001", FieldValidator::numberUpperBoundReached().arg( 10000 ), FieldValidator::Error },
    { items.at( 2 ), "-1", FieldValidator::numberLowerBoundReached().arg( 0 ), FieldValidator::Error },
    { items.at( 2 ), "150", "", FieldValidator::Valid },

    // Attribute - SectorId Unique - SOFT <-100; 1000>
    { items.at( 3 ), "1", "", FieldValidator::Valid },
    { items.at( 3 ), "-100", "", FieldValidator::Valid },
    { items.at( 3 ), "13", FieldValidator::softUniqueFailed(), FieldValidator::Warning }, // there should already be feature with such value
    { items.at( 3 ), "14", "", FieldValidator::Valid },
    { items.at( 3 ), "14sad", FieldValidator::numberInvalid(), FieldValidator::Error },
    { items.at( 3 ), "-", FieldValidator::numberInvalid(), FieldValidator::Error },
    { items.at( 3 ), ".", FieldValidator::numberInvalid(), FieldValidator::Error },
    { items.at( 3 ), "14", "", FieldValidator::Valid },

    // Attribute - Occupied Expression, must be TRUE - HARD, expression descriptionn: 'Must be true'
    { items.at( 4 ), false, QStringLiteral( "Must be true" ), FieldValidator::Error },
    { items.at( 4 ), true, "", FieldValidator::Valid },

    // Attribure - DateTime(datetime) Not NULL - HARD, format: yyyy-MM-dd HH:mm:ss (default)
    { items.at( 5 ), QVariant(), FieldValidator::hardNotNullFailed(), FieldValidator::Error },
    { items.at( 5 ), QVariant( QDateTime::fromString( "2020-03-10 10:40:30", "yyyy-MM-dd HH:mm:ss" ) ), "", FieldValidator::Valid },

    // Attribure - LastEdit(date) Not NULL - HARD, format: dd-MM-yyyy (custom)
    { items.at( 6 ), QVariant(), FieldValidator::hardNotNullFailed(), FieldValidator::Error },
    { items.at( 6 ), QVariant( QDateTime::fromString( "29-10-1998", "dd-MM-yyyy" ) ), "", FieldValidator::Valid },

    // Attribute - Hash Unique - HARD
    { items.at( 7 ), QVariant(), "", FieldValidator::Valid },
    { items.at( 7 ), "1", FieldValidator::hardUniqueFailed(), FieldValidator::Error },
    { items.at( 7 ), QVariant(), "", FieldValidator::Valid },
    { items.at( 7 ), "2", "", FieldValidator::Valid },

    // Attribute - Code Length limit 5
    { items.at( 8 ), "", "", FieldValidator::Valid },
    { items.at( 8 ), "f", "", FieldValidator::Valid },
    { items.at( 8 ), "fi", "", FieldValidator::Valid },
    { items.at( 8 ), "five ", "", FieldValidator::Valid },
    { items.at( 8 ), "five chars limit", FieldValidator::textTooLong().arg( 5 ), FieldValidator::Error },
    { items.at( 8 ), "five ", "", FieldValidator::Valid }
  };

  for ( const testunit &unit : testunits )
  {
    const FormItem *item = controller.formItem( unit.id );
    controller.setFormValue( unit.id, unit.value );

    QCOMPARE( item->validationMessage(), unit.expectedValidationMessage );
    QCOMPARE( item->validationStatus(), unit.expectedValidationStatus );
  }

  QCOMPARE( controller.hasValidationErrors(), false );

  // invalidate some attribute and check if hasValidationErrors responds correctly
  controller.setFormValue( items.at( 8 ), "five chars limit" );
  QCOMPARE( controller.hasValidationErrors(), true );

  controller.setFormValue( items.at( 8 ), "five " );
  QCOMPARE( controller.hasValidationErrors(), false );

  // Try assigning different features and values to see if the state is reseted
  QgsFeature feat2( flySectorLayer->dataProvider()->fields() );
  feat2.setValid( true );
  FeatureLayerPair pair2( feat2, flySectorLayer );

  controller.setFeatureLayerPair( pair2 );

  QCOMPARE( controller.hasValidationErrors(), true );
}

void TestAttributeController::testExpressions()
{
  QString projectDir = TestUtils::testDataDir() + "/expressions";
  QString projectName = "project.qgz";

  QVERIFY( QgsProject::instance()->read( projectDir + "/" + projectName ) );

  QgsMapLayer *layer = QgsProject::instance()->mapLayersByName( QStringLiteral( "survey" ) ).at( 0 );
  QgsVectorLayer *surveyLayer = static_cast<QgsVectorLayer *>( layer );

  QVERIFY( surveyLayer && surveyLayer->isValid() );

  QgsFeature feat;
  feat.setValid( true );
  feat.setFields( surveyLayer->fields(), true );
  FeatureLayerPair pair( feat, surveyLayer );

  AttributeController controller;
  controller.setFeatureLayerPair( pair );

  /* Attributes:
   *  - fid
   *  - text1(string)
   *  - text2(string)
   *  - text_exp(string)    "text1" + "text2"
   *  - num1(float)
   *  - num2(float)
   *  - num_exp(float)       "num1" + "num2"
   *  - text3(string)
   *  - text4(string)    attribute(@current_feature , 'text3')
   */

  QCOMPARE( controller.hasValidationErrors(), false );

  const TabItem *tab = controller.tabItem( 0 );
  const QVector<QUuid> items = tab->formItems();
  QCOMPARE( items.size(), 9 );

  struct testTwoFields
  {
    QUuid id1;
    QVariant value1;
    QUuid id2;
    QVariant value2;
    QUuid expectedId;
    QVariant expectedValue;
  };

  QList<testTwoFields> unitsTwoFields
  {
    { items.at( 1 ), QVariant( "1" ), items.at( 2 ), QVariant( "2" ), items.at( 3 ), QVariant( "12" ) },
    { items.at( 4 ), QVariant( 1 ), items.at( 5 ), QVariant( 2 ), items.at( 6 ), QVariant( 3 ) },
  };

  for ( const testTwoFields &unit : unitsTwoFields )
  {
    const FormItem *item1 = controller.formItem( unit.id1 );
    const FormItem *item2 = controller.formItem( unit.id2 );
    const FormItem *itemExpected = controller.formItem( unit.expectedId );

    controller.setFormValue( unit.id1, unit.value1 );
    controller.setFormValue( unit.id2, unit.value2 );

    QCOMPARE( controller.featureLayerPair().feature().attribute( item1->fieldIndex() ), unit.value1 );
    QCOMPARE( controller.featureLayerPair().feature().attribute( item2->fieldIndex() ), unit.value2 );
    QCOMPARE( controller.featureLayerPair().feature().attribute( itemExpected->fieldIndex() ), unit.expectedValue );
  }

  struct testSingleField
  {
    QUuid id;
    QVariant value;
    QUuid expectedId;
    QVariant expectedValue;
  };

  QList<testSingleField> unitsSingleField
  {
    { items.at( 7 ), QVariant( "A" ), items.at( 8 ), QVariant( "A" ) },
  };

  for ( const testSingleField &unit : unitsSingleField )
  {
    const FormItem *item = controller.formItem( unit.id );
    const FormItem *itemExpected = controller.formItem( unit.expectedId );

    controller.setFormValue( unit.id, unit.value );

    QCOMPARE( controller.featureLayerPair().feature().attribute( item->fieldIndex() ), unit.value );
    QCOMPARE( controller.featureLayerPair().feature().attribute( itemExpected->fieldIndex() ), unit.expectedValue );
  }

  QString uuid = controller.featureLayerPair().feature().attribute( 9 ).toString();
  pair = controller.featureLayerPair();

  // set another feature
  QgsFeature feat2;
  feat2.setValid( true );
  feat2.setFields( surveyLayer->fields(), true );
  FeatureLayerPair pair2( feat2, surveyLayer );
  controller.setFeatureLayerPair( pair2 );
  for ( int i = 0; i > surveyLayer->fields().count(); i++ )
  {
    QCOMPARE( controller.featureLayerPair().feature().attribute( i ), QVariant() );
  }

  // set initial fetuare again and check that field values are the same
  pair.featureRef().setId( 99 );
  controller.setFeatureLayerPair( pair );
  QCOMPARE( controller.featureLayerPair().feature().attribute( 1 ), QVariant( "1" ) );
  QCOMPARE( controller.featureLayerPair().feature().attribute( 2 ), QVariant( "2" ) );
  QCOMPARE( controller.featureLayerPair().feature().attribute( 3 ), QVariant( "12" ) );
  QCOMPARE( controller.featureLayerPair().feature().attribute( 4 ), QVariant( 1 ) );
  QCOMPARE( controller.featureLayerPair().feature().attribute( 5 ), QVariant( 2 ) );
  QCOMPARE( controller.featureLayerPair().feature().attribute( 6 ), QVariant( 3 ) );
  QCOMPARE( controller.featureLayerPair().feature().attribute( 7 ), QVariant( "A" ) );
  QCOMPARE( controller.featureLayerPair().feature().attribute( 8 ), QVariant( "A" ) );
  QCOMPARE( controller.featureLayerPair().feature().attribute( 9 ), uuid );
}

void TestAttributeController::testRawValue()
{
  QString projectDir = TestUtils::testDataDir() + "/expressions";
  QString projectName = "project.qgz";

  QVERIFY( QgsProject::instance()->read( projectDir + "/" + projectName ) );

  QgsMapLayer *layer = QgsProject::instance()->mapLayersByName( QStringLiteral( "survey" ) ).at( 0 );
  QgsVectorLayer *surveyLayer = static_cast<QgsVectorLayer *>( layer );

  QVERIFY( surveyLayer && surveyLayer->isValid() );

  QgsFeature feat;
  feat.setValid( true );
  feat.setFields( surveyLayer->fields(), true );
  FeatureLayerPair pair( feat, surveyLayer );

  AttributeController controller;
  controller.setFeatureLayerPair( pair );

  /* Attributes:
   *  - fid
   *  - text1(string)
   *  - text2(string)
   *  - text_exp(string)    "text1" + "text2"
   *  - num1(float)
   *  - num2(float)
   *  - num_exp(float)       "num1" + "num2"
   *  - text3(string)
   *  - text4(string)    attribute(@current_feature , 'text3')
   */

  QCOMPARE( controller.hasValidationErrors(), false );

  const TabItem *tab = controller.tabItem( 0 );
  const QVector<QUuid> items = tab->formItems();
  QCOMPARE( items.size(), 9 );

  struct testunit
  {
    QUuid id;
    QVariant value;
    QVariant expectedValue;
    QVariant rawValue;
    QString expectedValidationMessage;
    FieldValidator::ValidationStatus expectedValidationStatus;
  };

  QList<testunit> testunits
  {
    { items.at( 1 ), QVariant( 1 ), QVariant( "1" ), QVariant( "1" ), "", FieldValidator::Valid },
    { items.at( 1 ), QVariant( "1" ), QVariant( "1" ), QVariant( "1" ), "", FieldValidator::Valid },
    { items.at( 4 ), QVariant( "a" ), QVariant(), QVariant( "a" ), FieldValidator::numberInvalid(), FieldValidator::Error },
    { items.at( 4 ), QVariant( "1" ), QVariant( 1 ), QVariant( "1" ), "", FieldValidator::Valid },
    { items.at( 4 ), QVariant( 1 ), QVariant( 1 ), QVariant( 1 ), "", FieldValidator::Valid },
  };

  for ( const testunit &unit : testunits )
  {
    const FormItem *item = controller.formItem( unit.id );

    controller.setFormValue( unit.id, unit.value );

    QCOMPARE( controller.featureLayerPair().feature().attribute( item->fieldIndex() ), unit.expectedValue );
    QCOMPARE( item->rawValue(), unit.rawValue );
    QCOMPARE( item->validationMessage(), unit.expectedValidationMessage );
    QCOMPARE( item->validationStatus(), unit.expectedValidationStatus );
  }
}

void TestAttributeController::testFieldsOutsideForm()
{
  QString projectDir = TestUtils::testDataDir() + "/expressions";
  QString projectName = "project.qgz";

  QVERIFY( QgsProject::instance()->read( projectDir + "/" + projectName ) );

  QgsMapLayer *layer = QgsProject::instance()->mapLayersByName( QStringLiteral( "points" ) ).at( 0 );
  QgsVectorLayer *surveyLayer = static_cast<QgsVectorLayer *>( layer );

  QVERIFY( surveyLayer && surveyLayer->isValid() );

  QgsFeature feat;
  feat.setValid( true );
  feat.setFields( surveyLayer->fields(), true );
  FeatureLayerPair pair( feat, surveyLayer );

  AttributeController controller;
  controller.setFeatureLayerPair( pair );

  QCOMPARE( controller.hasValidationErrors(), false );

  const TabItem *tab = controller.tabItem( 0 );
  const QVector<QUuid> items = tab->formItems();
  QCOMPARE( items.size(), 8 );

  struct testcase
  {
    QUuid id;
    QVariant value;
    QVariant expectedText;
    QVariant expectedText2;
    QVariant expectedNum;
    QVariant expectedNum2;
  };

  QList<testcase> testCases
  {
    { items.at( 0 ), QVariant( "1" ), QVariant( "1" ), QVariant( "1 on update" ), QVariant(), QVariant() },
    { items.at( 2 ), QVariant( 2 ), QVariant( "1" ), QVariant( "1 on update" ), QVariant( 2 ), QVariant( 102 ) },
  };

  for ( const testcase &t : testCases )
  {
    const FormItem *item = controller.formItem( t.id );

    controller.setFormValue( t.id, t.value );

    QCOMPARE( controller.featureLayerPair().feature().attribute( 1 ), t.expectedText );
    QCOMPARE( controller.featureLayerPair().feature().attribute( 2 ), t.expectedText2 );
    QCOMPARE( controller.featureLayerPair().feature().attribute( 3 ), t.expectedNum );
    QVariant v = controller.featureLayerPair().feature().attribute( 4 );
    if ( v.isNull() )
    {
      QVERIFY( t.expectedNum2.isNull() );
    }
    else
    {
      QCOMPARE( controller.featureLayerPair().feature().attribute( 4 ), t.expectedNum2 );
    }
  }
}

void TestAttributeController::testPhotoRenaming()
{
  QString projectName = QStringLiteral( "testPhotoRenaming" );
  QString projectDir = QDir::tempPath() + "/MM_test_projects/" + projectName;

  QDir tempDir( projectDir );
  QVERIFY( tempDir.removeRecursively() );

  QVERIFY( InputUtils::cpDir( TestUtils::testDataDir() + "/test_photo_rename", projectDir ) );

  QVERIFY( QFile::exists( projectDir + QStringLiteral( "/image1.jpg" ) ) );
  QVERIFY( QFile::exists( projectDir + QStringLiteral( "/image2.jpg" ) ) );
  QVERIFY( QFile::exists( projectDir + QStringLiteral( "/media/image3.jpg" ) ) );
  QVERIFY( QFile::exists( projectDir + QStringLiteral( "/media/image4.jpg" ) ) );
  QVERIFY( QFile::exists( projectDir + QStringLiteral( "/media/with_slash/image5.jpg" ) ) );
  QVERIFY( QFile::exists( projectDir + QStringLiteral( "/media/with_slash/image6.jpg" ) ) );
  QVERIFY( QFile::exists( projectDir + QStringLiteral( "/test_photo_rename.qgz" ) ) );

  QVERIFY( !QFile::exists( projectDir + QStringLiteral( "/image_mynotes.jpg" ) ) );
  QVERIFY( !QFile::exists( projectDir + QStringLiteral( "/photos/Survey.jpg" ) ) );
  QVERIFY( !QDir().exists( projectDir + QStringLiteral( "/media/with_slash/custom_photo_name_format" ) ) );
  QVERIFY( !QDir().exists( projectDir + QStringLiteral( "/custom_photo_name_format" ) ) );

  QVERIFY( QgsProject::instance()->read( projectDir + QStringLiteral( "/test_photo_rename.qgz" ) ) );

  QgsMapLayer *layer = QgsProject::instance()->mapLayersByName( QStringLiteral( "Survey" ) ).at( 0 );
  QgsVectorLayer *surveyLayer = static_cast<QgsVectorLayer *>( layer );

  QVERIFY( surveyLayer && surveyLayer->isValid() );

  QgsFeature feat( surveyLayer->fields() );
  FeatureLayerPair pair( feat, surveyLayer );

  AttributeController controller;
  controller.setFeatureLayerPair( pair );

  const TabItem *tab = controller.tabItem( 0 );
  const QVector<QUuid> items = tab->formItems();
  QCOMPARE( items.size(), 9 );

  //
  // Attachment fields:
  // 3 - photo
  // 4 - photo_with_slash
  // 5 - photo_in_subfolder_relative_to_project_path -> subfolder 'media'
  // 6 - photo_in_subfolder_relative_to_default_path -> subfolder 'media'
  // 7 - photo_with_slash_in_subfolder_relative_to_project_path -> subfolder 'media/with_slash'
  // 8 - photo_with_slash_in_subfolder_relative_to_default_path -> subfolder 'media/with_slash'
  //

  controller.setFormValue( items.at( 2 ), QStringLiteral( "mynotes " ) );

  // These are the field values set by QML code after attaching a photo
  controller.setFormValue( items.at( 3 ), QStringLiteral( "image1.jpg" ) );
  controller.setFormValue( items.at( 4 ), QStringLiteral( "image2.jpg" ) );
  controller.setFormValue( items.at( 5 ), QStringLiteral( "media/image3.jpg" ) );
  controller.setFormValue( items.at( 6 ), QStringLiteral( "image4.jpg" ) );
  controller.setFormValue( items.at( 7 ), QStringLiteral( "media/with_slash/image5.jpg" ) );
  controller.setFormValue( items.at( 8 ), QStringLiteral( "image6.jpg" ) );

  controller.save();

  struct testcase
  {
    QString originalPath;
    QString expectedNewPath;
    int fieldIdx;
    QString expectedNewFieldValue;
  };

  QList<testcase> testcases;

  QString originalPath;
  QString expectedNewPath;
  int fieldIdx;
  QString expectedNewFieldValue;

  const FormItem *fieldToTest;

  //
  // Field "photo"
  //  - Contains custom photo name expression
  //  - Does not contain any default path definition
  //  - Stores paths relative to project path
  //

  fieldIdx = 3;
  fieldToTest = controller.formItem( items.at( fieldIdx ) );
  QCOMPARE( fieldToTest->name(), QStringLiteral( "photo" ) );

  originalPath = projectDir + QStringLiteral( "/image1.jpg" );
  expectedNewPath = projectDir + QStringLiteral( "/image_mynotes.jpg" );
  expectedNewFieldValue = QStringLiteral( "image_mynotes.jpg" );

  testcases << testcase{ originalPath, expectedNewPath, fieldIdx, expectedNewFieldValue };

  //
  // Field "photo_with_slash"
  //  - Contains custom photo name expression with subfolder
  //  - Does not contain any default path definition
  //  - Stores paths relative to project path
  //

  fieldIdx = 4;
  fieldToTest = controller.formItem( items.at( fieldIdx ) );
  QCOMPARE( fieldToTest->name(), QStringLiteral( "photo_with_slash" ) );

  originalPath = projectDir + QStringLiteral( "/image2.jpg" );
  expectedNewPath = projectDir + QStringLiteral( "/photos/Survey.jpg" );
  expectedNewFieldValue = QStringLiteral( "photos/Survey.jpg" );

  testcases << testcase{ originalPath, expectedNewPath, fieldIdx, expectedNewFieldValue };

  //
  // Field "photo_in_subfolder_relative_to_project_path"
  //  - Contains custom photo name expression (no subfolder there)
  //  - Images should be stored inside folder 'media' (via default path in the field config)
  //  - Stores paths relative to project path (folder should be part of the field value)
  //

  fieldIdx = 5;
  fieldToTest = controller.formItem( items.at( fieldIdx ) );
  QCOMPARE( fieldToTest->name(), QStringLiteral( "photo_in_subfolder_relative_to_project_path" ) );

  originalPath = projectDir + QStringLiteral( "/media/image3.jpg" );
  expectedNewPath = projectDir + QStringLiteral( "/media/Survey_1.jpg" );
  expectedNewFieldValue = QStringLiteral( "media/Survey_1.jpg" );

  testcases << testcase{ originalPath, expectedNewPath, fieldIdx, expectedNewFieldValue };

  //
  // Field "photo_in_subfolder_relative_to_default_path"
  //  - Contains custom photo name expression (no subfolder there)
  //  - Images should be stored inside folder 'media' (via default path in the field config)
  //  - Stores paths relative to default path (folder should not be part of the field value)
  //

  fieldIdx = 6;
  fieldToTest = controller.formItem( items.at( fieldIdx ) );
  QCOMPARE( fieldToTest->name(), QStringLiteral( "photo_in_subfolder_relative_to_default_path" ) );

  originalPath = projectDir + QStringLiteral( "/media/image4.jpg" );
  expectedNewPath = projectDir + QStringLiteral( "/media/Survey_2.jpg" );
  expectedNewFieldValue = QStringLiteral( "Survey_2.jpg" );

  testcases << testcase{ originalPath, expectedNewPath, fieldIdx, expectedNewFieldValue };

  //
  // Field "photo_with_slash_in_subfolder_relative_to_project_path"
  //  - Contains custom photo name expression with subfolder 'custom_photo_name_format'
  //  - Images should be stored inside folder 'media/with_slash' (via default path in the field config)
  //  - Stores paths relative to project path (folder should be part of the field value)
  //
  //  - as a result, image should be stored in 'media/with_slash/custom_photo_name_format/*'
  //

  fieldIdx = 7;
  fieldToTest = controller.formItem( items.at( fieldIdx ) );
  QCOMPARE( fieldToTest->name(), QStringLiteral( "photo_with_slash_in_subfolder_relative_to_project_path" ) );

  originalPath = projectDir + QStringLiteral( "/media/with_slash/image5.jpg" );
  expectedNewPath = projectDir + QStringLiteral( "/media/with_slash/custom_photo_name_format/Survey_1.jpg" );
  expectedNewFieldValue = QStringLiteral( "media/with_slash/custom_photo_name_format/Survey_1.jpg" );

  testcases << testcase{ originalPath, expectedNewPath, fieldIdx, expectedNewFieldValue };

  //
  // Field "photo_with_slash_in_subfolder_relative_to_default_path"
  //  - Contains custom photo name expression with subfolder 'custom_photo_name_format'
  //  - Images should be stored inside folder 'media/with_slash' (via default path in the field config)
  //  - Stores paths relative to default path (folder should not be part of the field value)
  //
  //  - this is kind-of project misconfiguration, the widget is configured to store photos
  //    in 'media/with_slash', but that is overriden by the custom photo name as it includes
  //    a subfolder and the project is configured to store paths relative to default path.
  //    The value in the field will include the photo name format, even though the widget
  //    will look for images inside 'media/with_slash' folder ... plugin should report this.
  //

  fieldIdx = 8;
  fieldToTest = controller.formItem( items.at( fieldIdx ) );
  QCOMPARE( fieldToTest->name(), QStringLiteral( "photo_with_slash_in_subfolder_relative_to_default_path" ) );

  originalPath = projectDir + QStringLiteral( "/media/with_slash/image6.jpg" );
  expectedNewPath = projectDir + QStringLiteral( "/media/with_slash/custom_photo_name_format/Survey_2.jpg" );
  expectedNewFieldValue = QStringLiteral( "custom_photo_name_format/Survey_2.jpg" );

  testcases << testcase{ originalPath, expectedNewPath, fieldIdx, expectedNewFieldValue };

  const QgsFeature f = controller.featureLayerPair().feature();

  for ( const auto &testcase : std::as_const( testcases ) )
  {
    qInfo() << QStringLiteral( "Testing field #%1" ).arg( testcase.fieldIdx );

    QVERIFY( !QFile::exists( testcase.originalPath ) );
    QVERIFY( QFile::exists( testcase.expectedNewPath ) );

    QCOMPARE( f.attribute( testcase.fieldIdx ), testcase.expectedNewFieldValue );
  }
}

void TestAttributeController::testPhotoReuseRenamesWithFreshExpressionValue()
{
  QString projectName = QStringLiteral( "testPhotoReuseRenamesWithFreshExpressionValue" );
  QString projectDir = QDir::tempPath() + "/MM_test_projects/" + projectName;

  QDir tempDir( projectDir );
  QVERIFY( tempDir.removeRecursively() );

  QVERIFY( InputUtils::cpDir( TestUtils::testDataDir() + "/test_photo_rename", projectDir ) );
  QVERIFY( QFile::exists( projectDir + QStringLiteral( "/image1.jpg" ) ) );

  QVERIFY( QgsProject::instance()->read( projectDir + QStringLiteral( "/test_photo_rename.qgz" ) ) );

  QgsMapLayer *layer = QgsProject::instance()->mapLayersByName( QStringLiteral( "Survey" ) ).at( 0 );
  QgsVectorLayer *surveyLayer = static_cast<QgsVectorLayer *>( layer );
  QVERIFY( surveyLayer && surveyLayer->isValid() );

  RememberAttributesController remController;
  remController.reset();
  remController.setRememberValuesAllowed( true );

  // feature 1: notes = "first" -> naming expression 'image_' + "notes" saves image_first.jpg
  QgsFeature feat1( surveyLayer->fields() );
  FeatureLayerPair pair1( feat1, surveyLayer );

  AttributeController controller1;
  controller1.setRememberAttributesController( &remController );
  controller1.setFeatureLayerPair( pair1 );

  const TabItem *tab1 = controller1.tabItem( 0 );
  const QVector<QUuid> items1 = tab1->formItems();

  // mark the photo field to be reused on the next new feature
  remController.setShouldRememberValue( surveyLayer, 3, true );

  controller1.setFormValue( items1.at( 2 ), QStringLiteral( "first" ) );
  controller1.setFormValue( items1.at( 3 ), QStringLiteral( "image1.jpg" ) );
  controller1.save();

  QVERIFY( QFile::exists( projectDir + QStringLiteral( "/image_first.jpg" ) ) );

  // feature 2 reuses the photo but has notes = "second" - expression must re-evaluate fresh
  QgsFeature feat2( surveyLayer->fields() );
  FeatureLayerPair pair2( feat2, surveyLayer );

  AttributeController controller2;
  controller2.setRememberAttributesController( &remController );
  controller2.setFeatureLayerPair( pair2 );

  const TabItem *tab2 = controller2.tabItem( 0 );
  const QVector<QUuid> items2 = tab2->formItems();

  controller2.setFormValue( items2.at( 2 ), QStringLiteral( "second" ) );
  controller2.save();

  const QgsFeature f2 = controller2.featureLayerPair().feature();

  QVERIFY( QFile::exists( projectDir + QStringLiteral( "/image_first.jpg" ) ) ); // untouched
  QVERIFY( QFile::exists( projectDir + QStringLiteral( "/image_second.jpg" ) ) ); // fresh name
  QCOMPARE( f2.attribute( 3 ), QStringLiteral( "image_second.jpg" ) );
}

void TestAttributeController::testPhotoRenamingNotRepeatedOnResave()
{
  QString projectName = QStringLiteral( "testPhotoRenamingNotRepeatedOnResave" );
  QString projectDir = QDir::tempPath() + "/MM_test_projects/" + projectName;

  QDir tempDir( projectDir );
  QVERIFY( tempDir.removeRecursively() );

  QVERIFY( InputUtils::cpDir( TestUtils::testDataDir() + "/test_photo_rename", projectDir ) );
  QVERIFY( QgsProject::instance()->read( projectDir + QStringLiteral( "/test_photo_rename.qgz" ) ) );

  QgsMapLayer *layer = QgsProject::instance()->mapLayersByName( QStringLiteral( "Survey" ) ).at( 0 );
  QgsVectorLayer *surveyLayer = static_cast<QgsVectorLayer *>( layer );
  QVERIFY( surveyLayer && surveyLayer->isValid() );

  RememberAttributesController remController;
  remController.reset();
  remController.setRememberValuesAllowed( true );

  QgsFeature feat1( surveyLayer->fields() );
  FeatureLayerPair pair1( feat1, surveyLayer );

  AttributeController controller1;
  controller1.setRememberAttributesController( &remController );
  controller1.setFeatureLayerPair( pair1 );

  const TabItem *tab1 = controller1.tabItem( 0 );
  const QVector<QUuid> items1 = tab1->formItems();

  remController.setShouldRememberValue( surveyLayer, 3, true );

  controller1.setFormValue( items1.at( 2 ), QStringLiteral( "first" ) );
  controller1.setFormValue( items1.at( 3 ), QStringLiteral( "image1.jpg" ) );
  controller1.save();

  QgsFeature feat2( surveyLayer->fields() );
  FeatureLayerPair pair2( feat2, surveyLayer );

  AttributeController controller2;
  controller2.setRememberAttributesController( &remController );
  controller2.setFeatureLayerPair( pair2 );

  const TabItem *tab2 = controller2.tabItem( 0 );
  const QVector<QUuid> items2 = tab2->formItems();

  controller2.setFormValue( items2.at( 2 ), QStringLiteral( "second" ) );
  controller2.save();

  QVERIFY( QFile::exists( projectDir + QStringLiteral( "/image_second.jpg" ) ) );

  // save the very same feature again without changing anything - must not re-trigger the rename
  controller2.save();

  QVERIFY( QFile::exists( projectDir + QStringLiteral( "/image_second.jpg" ) ) );
  QVERIFY( !QFile::exists( projectDir + QStringLiteral( "/image_second (1).jpg" ) ) );
}

void TestAttributeController::testReusedPhotoIsIndependentFile()
{
  QString projectName = QStringLiteral( "testReusedPhotoIsIndependentFile" );
  QString projectDir = QDir::tempPath() + "/MM_test_projects/" + projectName;

  QDir tempDir( projectDir );
  QVERIFY( tempDir.removeRecursively() );

  QVERIFY( InputUtils::cpDir( TestUtils::testDataDir() + "/test_photo_rename", projectDir ) );
  QVERIFY( QgsProject::instance()->read( projectDir + QStringLiteral( "/test_photo_rename.qgz" ) ) );

  QgsMapLayer *layer = QgsProject::instance()->mapLayersByName( QStringLiteral( "Survey" ) ).at( 0 );
  QgsVectorLayer *surveyLayer = static_cast<QgsVectorLayer *>( layer );
  QVERIFY( surveyLayer && surveyLayer->isValid() );

  RememberAttributesController remController;
  remController.reset();
  remController.setRememberValuesAllowed( true );

  QgsFeature feat1( surveyLayer->fields() );
  FeatureLayerPair pair1( feat1, surveyLayer );

  AttributeController controller1;
  controller1.setRememberAttributesController( &remController );
  controller1.setFeatureLayerPair( pair1 );

  const TabItem *tab1 = controller1.tabItem( 0 );
  const QVector<QUuid> items1 = tab1->formItems();

  remController.setShouldRememberValue( surveyLayer, 3, true );

  controller1.setFormValue( items1.at( 2 ), QStringLiteral( "first" ) );
  controller1.setFormValue( items1.at( 3 ), QStringLiteral( "image1.jpg" ) );
  controller1.save();

  QVERIFY( QFile::exists( projectDir + QStringLiteral( "/image_first.jpg" ) ) );

  QgsFeature feat2( surveyLayer->fields() );
  FeatureLayerPair pair2( feat2, surveyLayer );

  AttributeController controller2;
  controller2.setRememberAttributesController( &remController );
  controller2.setFeatureLayerPair( pair2 );

  const QString reusedRelativePath = controller2.featureLayerPair().feature().attribute( 3 ).toString();
  QVERIFY( !reusedRelativePath.isEmpty() );
  // must be its own file, not literally feature 1's path
  QVERIFY( reusedRelativePath != QStringLiteral( "image_first.jpg" ) );

  const QString reusedAbsolutePath = projectDir + "/" + reusedRelativePath;
  QVERIFY( QFile::exists( reusedAbsolutePath ) );
  QVERIFY( QFile::exists( projectDir + QStringLiteral( "/image_first.jpg" ) ) );

  // removing feature 2's file directly must not affect feature 1's, since they're independent
  QVERIFY( QFile::remove( reusedAbsolutePath ) );
  QVERIFY( QFile::exists( projectDir + QStringLiteral( "/image_first.jpg" ) ) );
}

void TestAttributeController::testReusedPhotoFollowsPathExpression()
{
  QString projectName = QStringLiteral( "testReusedPhotoFollowsPathExpression" );
  QString projectDir = QDir::tempPath() + "/MM_test_projects/" + projectName;

  QDir tempDir( projectDir );
  QVERIFY( tempDir.removeRecursively() );

  QVERIFY( InputUtils::cpDir( TestUtils::testDataDir() + "/test_photo_rename", projectDir ) );
  QVERIFY( QgsProject::instance()->read( projectDir + QStringLiteral( "/test_photo_rename.qgz" ) ) );

  QgsMapLayer *layer = QgsProject::instance()->mapLayersByName( QStringLiteral( "Survey" ) ).at( 0 );
  QgsVectorLayer *surveyLayer = static_cast<QgsVectorLayer *>( layer );
  QVERIFY( surveyLayer && surveyLayer->isValid() );

  // photos are stored in a subfolder named after the "notes" field, relative to the project
  QVariantMap config = surveyLayer->editorWidgetSetup( 3 ).config();
  config[ QStringLiteral( "RelativeStorage" ) ] = 1;
  config[ QStringLiteral( "PropertyCollection" ) ] = QVariantMap
  {
    {
      QStringLiteral( "properties" ), QVariantMap
      {
        { QStringLiteral( "propertyRootPath" ), QVariantMap { { QStringLiteral( "expression" ), QStringLiteral( "@project_folder + '/Photos/' + \"notes\"" ) } } }
      }
    }
  };
  surveyLayer->setEditorWidgetSetup( 3, QgsEditorWidgetSetup( QStringLiteral( "ExternalResource" ), config ) );

  // without photo naming, renamePhotos() does not move the file, so the reused copy is only moved by the fix
  QgsProject::instance()->removeEntry( QStringLiteral( "Mergin" ), QStringLiteral( "PhotoNaming/%1/%2" ).arg( surveyLayer->id(), surveyLayer->fields().at( 3 ).name() ) );

  QVERIFY( QDir().mkpath( projectDir + QStringLiteral( "/Photos/Open" ) ) );
  QVERIFY( QFile::copy( projectDir + QStringLiteral( "/image1.jpg" ), projectDir + QStringLiteral( "/Photos/Open/image1.jpg" ) ) );

  RememberAttributesController remController;
  remController.reset();
  remController.setRememberValuesAllowed( true );

  // feature 1 with its own photo
  QgsFeature feat1( surveyLayer->fields() );
  AttributeController controller1;
  controller1.setRememberAttributesController( &remController );
  controller1.setFeatureLayerPair( FeatureLayerPair( feat1, surveyLayer ) );

  const QVector<QUuid> items1 = controller1.tabItem( 0 )->formItems();
  remController.setShouldRememberValue( surveyLayer, 3, true );

  controller1.setFormValue( items1.at( 2 ), QStringLiteral( "Open" ) );
  controller1.setFormValue( items1.at( 3 ), QStringLiteral( "Photos/Open/image1.jpg" ) );
  controller1.save();

  QCOMPARE( controller1.featureLayerPair().feature().attribute( 3 ).toString(), QStringLiteral( "Photos/Open/image1.jpg" ) );

  // features 2 and 3 reuse the photo, their folder is only known once "notes" is filled in
  const QStringList folders = { QStringLiteral( "Pending" ), QStringLiteral( "Done" ) };
  for ( const QString &folder : folders )
  {
    QgsFeature feat( surveyLayer->fields() );
    AttributeController controller;
    controller.setRememberAttributesController( &remController );
    controller.setFeatureLayerPair( FeatureLayerPair( feat, surveyLayer ) );

    QVERIFY( !controller.featureLayerPair().feature().attribute( 3 ).toString().isEmpty() );

    const QVector<QUuid> items = controller.tabItem( 0 )->formItems();
    controller.setFormValue( items.at( 2 ), folder );
    controller.save();

    const QString photoPath = controller.featureLayerPair().feature().attribute( 3 ).toString();
    QVERIFY( photoPath.startsWith( QStringLiteral( "Photos/%1/" ).arg( folder ) ) );
    QVERIFY( QFile::exists( projectDir + "/" + photoPath ) );
  }

  // the original photo is untouched and no temporary copy is left in the project folder
  QVERIFY( QFile::exists( projectDir + QStringLiteral( "/Photos/Open/image1.jpg" ) ) );
  QVERIFY( QDir( projectDir ).entryList( { QStringLiteral( "2*.jpg" ) }, QDir::Files ).isEmpty() );
}

void TestAttributeController::testPhotoRenamingCollisionWithDotInName()
{
  QString projectName = QStringLiteral( "testPhotoRenamingCollisionWithDotInName" );
  QString projectDir = QDir::tempPath() + "/MM_test_projects/" + projectName;

  QDir tempDir( projectDir );
  QVERIFY( tempDir.removeRecursively() );

  QVERIFY( InputUtils::cpDir( TestUtils::testDataDir() + "/test_photo_rename", projectDir ) );
  QVERIFY( QFile::exists( projectDir + QStringLiteral( "/image1.jpg" ) ) );

  // "photo" naming expression is 'image_' + "notes", so a dot in notes lands in the name too
  const QString collidingPath = projectDir + QStringLiteral( "/image_my.notes.jpg" );
  QVERIFY( QFile::copy( projectDir + QStringLiteral( "/image1.jpg" ), collidingPath ) );
  QVERIFY( QFile::exists( collidingPath ) );

  QVERIFY( QgsProject::instance()->read( projectDir + QStringLiteral( "/test_photo_rename.qgz" ) ) );

  QgsMapLayer *layer = QgsProject::instance()->mapLayersByName( QStringLiteral( "Survey" ) ).at( 0 );
  QgsVectorLayer *surveyLayer = static_cast<QgsVectorLayer *>( layer );
  QVERIFY( surveyLayer && surveyLayer->isValid() );

  QgsFeature feat( surveyLayer->fields() );
  FeatureLayerPair pair( feat, surveyLayer );

  AttributeController controller;
  controller.setFeatureLayerPair( pair );

  const TabItem *tab = controller.tabItem( 0 );
  const QVector<QUuid> items = tab->formItems();

  controller.setFormValue( items.at( 2 ), QStringLiteral( "my.notes" ) );
  controller.setFormValue( items.at( 3 ), QStringLiteral( "image1.jpg" ) );

  controller.save();

  const QgsFeature f = controller.featureLayerPair().feature();

  QVERIFY( QFile::exists( collidingPath ) ); // untouched
  QVERIFY( !QFile::exists( projectDir + QStringLiteral( "/image_my (1).notes.jpg" ) ) );
  QVERIFY( QFile::exists( projectDir + QStringLiteral( "/image_my.notes (1).jpg" ) ) );
  QCOMPARE( f.attribute( 3 ), QStringLiteral( "image_my.notes (1).jpg" ) );
}

void TestAttributeController::testHtmlAndTextWidgets()
{
  QString projectDir = TestUtils::testDataDir() + "/expressions";
  QString projectName = "project.qgz";

  QVERIFY( QgsProject::instance()->read( projectDir + "/" + projectName ) );

  QgsMapLayer *layer = QgsProject::instance()->mapLayersByName( QStringLiteral( "points" ) ).at( 0 );
  QgsVectorLayer *surveyLayer = static_cast<QgsVectorLayer *>( layer );

  QVERIFY( surveyLayer && surveyLayer->isValid() );

  QgsFeature feat;
  feat.setValid( true );
  feat.setFields( surveyLayer->fields(), true );
  FeatureLayerPair pair( feat, surveyLayer );

  AttributeController controller;
  controller.setFeatureLayerPair( pair );

  QCOMPARE( controller.hasValidationErrors(), false );

  const TabItem *tab = controller.tabItem( 0 );
  const QVector<QUuid> items = tab->formItems();
  QCOMPARE( items.size(), 8 );

  const auto htmlItem = controller.formItem( items.at( 3 ) );
  QCOMPARE( htmlItem->editorWidgetType(), "richtext" );
  QCOMPARE( htmlItem->editorWidgetConfig().value( "UseHtml" ).toBool(), true );

  const auto textItem = controller.formItem( items.at( 4 ) );
  QCOMPARE( textItem->editorWidgetType(), "richtext" );
  QCOMPARE( textItem->editorWidgetConfig().value( "UseHtml" ).toBool(), false );

  const auto spacerItem = controller.formItem( items.at( 5 ) );
  QCOMPARE( spacerItem->editorWidgetType(), "spacer" );
  QCOMPARE( spacerItem->editorWidgetConfig().value( "IsHLine" ).toBool(), true );

  const auto hLineItem = controller.formItem( items.at( 6 ) );
  QCOMPARE( hLineItem->editorWidgetType(), "spacer" );
  QCOMPARE( hLineItem->editorWidgetConfig().value( "IsHLine" ).toBool(), false );

  // update one field on which both HTML and Text widgets depends
  auto field = controller.formItem( items.at( 0 ) );
  QCOMPARE( field->name(), "text" );
  controller.setFormValue( field->id(), "my new text" );

  QCOMPARE( htmlItem->rawValue(), "<span>my new text on update</span>" );
  QCOMPARE( textItem->rawValue(), "my new text on update" );
}

void TestAttributeController::testVirtualFields()
{
  QString projectDir = TestUtils::testDataDir() + "/expressions";
  QString projectName = "project.qgz";

  QVERIFY( QgsProject::instance()->read( projectDir + "/" + projectName ) );

  QgsMapLayer *layer = QgsProject::instance()->mapLayersByName( QStringLiteral( "points" ) ).at( 0 );
  QgsVectorLayer *surveyLayer = static_cast<QgsVectorLayer *>( layer );

  QVERIFY( surveyLayer && surveyLayer->isValid() );

  QgsFeature feat;
  feat.setValid( true );
  feat.setFields( surveyLayer->fields(), true );
  FeatureLayerPair pair( feat, surveyLayer );

  AttributeController controller;
  controller.setFeatureLayerPair( pair );

  QCOMPARE( controller.hasValidationErrors(), false );

  const TabItem *tab = controller.tabItem( 0 );
  const QVector<QUuid> items = tab->formItems();
  QCOMPARE( items.size(), 8 );

  // A/ virtual field in form
  const auto virtualFieldItem = controller.formItem( items.at( 7 ) );
  QCOMPARE( virtualFieldItem->name(), "vitualfield2" );

  // update  field on which virtualField2 in form depends ("num" field)
  auto field = controller.formItem( items.at( 2 ) );
  QCOMPARE( field->name(), "num" );
  controller.setFormValue( field->id(), 333 );
  QCOMPARE( virtualFieldItem->rawValue(), 333 );

  // B/ virtual field not in form
  QCOMPARE( controller.featureLayerPair().feature().fieldNameIndex( "vitualfield2" ), 6 );
  // update  field on which virtualField in form depends ("text" field)
  auto field2 = controller.formItem( items.at( 0 ) );
  QCOMPARE( field2->name(), "text" );

  controller.setFormValue( field2->id(), "my new text" );
  QCOMPARE( controller.featureLayerPair().feature().attribute( 1 ), "my new text" );
  controller.setFormValue( field2->id(), "my new text2" );
  QCOMPARE( controller.featureLayerPair().feature().attribute( 1 ), "my new text2" );
}

void TestAttributeController::testPhotoSketchingSave()
{
  const QString projectName = QStringLiteral( "testPhotoSketchSaving" );
  const QString projectDir = QDir::tempPath() + "/MM_test_projects/" + projectName;

  QDir tempDir( projectDir );
  QVERIFY( tempDir.removeRecursively() );

  QVERIFY( InputUtils::cpDir( TestUtils::testDataDir() + "/test_photo_rename", projectDir ) );

  QVERIFY( QFile::exists( projectDir + QStringLiteral( "/image1.jpg" ) ) );
  QVERIFY( QFile::exists( projectDir + QStringLiteral( "/image2.jpg" ) ) );
  QVERIFY( QFile::exists( projectDir + QStringLiteral( "/media/image3.jpg" ) ) );
  QVERIFY( QFile::exists( projectDir + QStringLiteral( "/media/image4.jpg" ) ) );
  QVERIFY( QFile::exists( projectDir + QStringLiteral( "/media/with_slash/image5.jpg" ) ) );
  QVERIFY( QFile::exists( projectDir + QStringLiteral( "/media/with_slash/image6.jpg" ) ) );
  QVERIFY( QFile::exists( projectDir + QStringLiteral( "/test_photo_rename.qgz" ) ) );

  QVERIFY( !QFile::exists( projectDir + QStringLiteral( "/image_mynotes.jpg" ) ) );
  QVERIFY( !QFile::exists( projectDir + QStringLiteral( "/photos/Survey.jpg" ) ) );
  QVERIFY( !QDir().exists( projectDir + QStringLiteral( "/media/with_slash/custom_photo_name_format" ) ) );
  QVERIFY( !QDir().exists( projectDir + QStringLiteral( "/custom_photo_name_format" ) ) );

  //create "sketches"
  InputUtils::copyFile( QStringLiteral( "%1/image1.jpg" ).arg( projectDir ), QStringLiteral( "%1/%2/image1.jpg" ).arg( QDir::tempPath(), projectName ) );
  ImageUtils::copyExifMetadata( QStringLiteral( "%1/photo.jpg" ).arg( TestUtils::testDataDir() ), QStringLiteral( "%1/%2/image1.jpg" ).arg( QDir::tempPath(), projectName ) );
  QVERIFY( QFile::exists( QStringLiteral( "%1/%2/image1.jpg" ).arg( QDir::tempPath(), projectName ) ) );

  InputUtils::copyFile( QStringLiteral( "%1/image2.jpg" ).arg( projectDir ), QStringLiteral( "%1/%2/image2.jpg" ).arg( QDir::tempPath(), projectName ) );
  ImageUtils::copyExifMetadata( QStringLiteral( "%1/photo.jpg" ).arg( TestUtils::testDataDir() ), QStringLiteral( "%1/%2/image2.jpg" ).arg( QDir::tempPath(), projectName ) );
  QVERIFY( QFile::exists( QStringLiteral( "%1/%2/image2.jpg" ).arg( QDir::tempPath(), projectName ) ) );

  InputUtils::copyFile( QStringLiteral( "%1/media/image3.jpg" ).arg( projectDir ), QStringLiteral( "%1/%2/image3.jpg" ).arg( QDir::tempPath(), projectName ) );
  ImageUtils::copyExifMetadata( QStringLiteral( "%1/photo.jpg" ).arg( TestUtils::testDataDir() ), QStringLiteral( "%1/%2/image3.jpg" ).arg( QDir::tempPath(), projectName ) );
  QVERIFY( QFile::exists( QStringLiteral( "%1/%2/image3.jpg" ).arg( QDir::tempPath(), projectName ) ) );

  InputUtils::copyFile( QStringLiteral( "%1/media/image4.jpg" ).arg( projectDir ), QStringLiteral( "%1/%2/image4.jpg" ).arg( QDir::tempPath(), projectName ) );
  ImageUtils::copyExifMetadata( QStringLiteral( "%1/photo.jpg" ).arg( TestUtils::testDataDir() ), QStringLiteral( "%1/%2/image4.jpg" ).arg( QDir::tempPath(), projectName ) );
  QVERIFY( QFile::exists( QStringLiteral( "%1/%2/image4.jpg" ).arg( QDir::tempPath(), projectName ) ) );

  InputUtils::copyFile( QStringLiteral( "%1/media/with_slash/image5.jpg" ).arg( projectDir ), QStringLiteral( "%1/%2/image5.jpg" ).arg( QDir::tempPath(), projectName ) );
  ImageUtils::copyExifMetadata( QStringLiteral( "%1/photo.jpg" ).arg( TestUtils::testDataDir() ), QStringLiteral( "%1/%2/image5.jpg" ).arg( QDir::tempPath(), projectName ) );
  QVERIFY( QFile::exists( QStringLiteral( "%1/%2/image5.jpg" ).arg( QDir::tempPath(), projectName ) ) );

  InputUtils::copyFile( QStringLiteral( "%1/media/with_slash/image6.jpg" ).arg( projectDir ), QStringLiteral( "%1/%2/image6.jpg" ).arg( QDir::tempPath(), projectName ) );
  ImageUtils::copyExifMetadata( QStringLiteral( "%1/photo.jpg" ).arg( TestUtils::testDataDir() ), QStringLiteral( "%1/%2/image6.jpg" ).arg( QDir::tempPath(), projectName ) );
  QVERIFY( QFile::exists( QStringLiteral( "%1/%2/image6.jpg" ).arg( QDir::tempPath(), projectName ) ) );


  QVERIFY( QgsProject::instance()->read( projectDir + QStringLiteral( "/test_photo_rename.qgz" ) ) );

  QgsMapLayer *layer = QgsProject::instance()->mapLayersByName( QStringLiteral( "Survey" ) ).at( 0 );
  QgsVectorLayer *surveyLayer = static_cast<QgsVectorLayer *>( layer );

  QVERIFY( surveyLayer && surveyLayer->isValid() );

  const QgsFeature feat( surveyLayer->fields() );
  const FeatureLayerPair pair( feat, surveyLayer );

  AttributeController controller;
  controller.setFeatureLayerPair( pair );
  const TabItem *tab = controller.tabItem( 0 );
  const QVector<QUuid> items = tab->formItems();
  QCOMPARE( items.size(), 9 );

  //
  // Attachment fields:
  // 3 - photo
  // 4 - photo_with_slash
  // 5 - photo_in_subfolder_relative_to_project_path -> subfolder 'media'
  // 6 - photo_in_subfolder_relative_to_default_path -> subfolder 'media'
  // 7 - photo_with_slash_in_subfolder_relative_to_project_path -> subfolder 'media/with_slash'
  // 8 - photo_with_slash_in_subfolder_relative_to_default_path -> subfolder 'media/with_slash'
  //

  // These are the field values set by QML code after attaching a photo
  controller.setFormValue( items.at( 2 ), QStringLiteral( "mynotes " ) );
  controller.setFormValue( items.at( 3 ), QStringLiteral( "image1.jpg" ) );
  controller.setFormValue( items.at( 4 ), QStringLiteral( "image2.jpg" ) );
  controller.setFormValue( items.at( 5 ), QStringLiteral( "media/image3.jpg" ) );
  controller.setFormValue( items.at( 6 ), QStringLiteral( "image4.jpg" ) );
  controller.setFormValue( items.at( 7 ), QStringLiteral( "media/with_slash/image5.jpg" ) );
  controller.setFormValue( items.at( 8 ), QStringLiteral( "image6.jpg" ) );

  controller.save();

  struct testCase
  {
    QString originalPath;
    QString expectedNewPath;
    int fieldIdx;
    QString expectedNewFieldValue;
  };

  QList<testCase> testCases;

  QString originalPath;
  QString expectedNewPath;
  int fieldIdx;
  QString expectedNewFieldValue;

  const FormItem *fieldToTest;

  //
  // Field "photo"
  //  - Contains custom photo name expression
  //  - Does not contain any default path definition
  //  - Stores paths relative to project path
  //

  fieldIdx = 3;
  fieldToTest = controller.formItem( items.at( fieldIdx ) );
  QCOMPARE( fieldToTest->name(), QStringLiteral( "photo" ) );

  originalPath = projectDir + QStringLiteral( "/image1.jpg" );
  expectedNewPath = projectDir + QStringLiteral( "/image_mynotes.jpg" );
  expectedNewFieldValue = QStringLiteral( "image_mynotes.jpg" );

  testCases << testCase{ originalPath, expectedNewPath, fieldIdx, expectedNewFieldValue };

  //
  // Field "photo_with_slash"
  //  - Contains custom photo name expression with subfolder
  //  - Does not contain any default path definition
  //  - Stores paths relative to project path
  //

  fieldIdx = 4;
  fieldToTest = controller.formItem( items.at( fieldIdx ) );
  QCOMPARE( fieldToTest->name(), QStringLiteral( "photo_with_slash" ) );

  originalPath = projectDir + QStringLiteral( "/image2.jpg" );
  expectedNewPath = projectDir + QStringLiteral( "/photos/Survey.jpg" );
  expectedNewFieldValue = QStringLiteral( "photos/Survey.jpg" );

  testCases << testCase{ originalPath, expectedNewPath, fieldIdx, expectedNewFieldValue };

  //
  // Field "photo_in_subfolder_relative_to_project_path"
  //  - Contains custom photo name expression (no subfolder there)
  //  - Images should be stored inside folder 'media' (via default path in the field config)
  //  - Stores paths relative to project path (folder should be part of the field value)
  //

  fieldIdx = 5;
  fieldToTest = controller.formItem( items.at( fieldIdx ) );
  QCOMPARE( fieldToTest->name(), QStringLiteral( "photo_in_subfolder_relative_to_project_path" ) );

  originalPath = projectDir + QStringLiteral( "/media/image3.jpg" );
  expectedNewPath = projectDir + QStringLiteral( "/media/Survey_1.jpg" );
  expectedNewFieldValue = QStringLiteral( "media/Survey_1.jpg" );

  testCases << testCase{ originalPath, expectedNewPath, fieldIdx, expectedNewFieldValue };

  //
  // Field "photo_in_subfolder_relative_to_default_path"
  //  - Contains custom photo name expression (no subfolder there)
  //  - Images should be stored inside folder 'media' (via default path in the field config)
  //  - Stores paths relative to default path (folder should not be part of the field value)
  //

  fieldIdx = 6;
  fieldToTest = controller.formItem( items.at( fieldIdx ) );
  QCOMPARE( fieldToTest->name(), QStringLiteral( "photo_in_subfolder_relative_to_default_path" ) );

  originalPath = projectDir + QStringLiteral( "/media/image4.jpg" );
  expectedNewPath = projectDir + QStringLiteral( "/media/Survey_2.jpg" );
  expectedNewFieldValue = QStringLiteral( "Survey_2.jpg" );

  testCases << testCase{ originalPath, expectedNewPath, fieldIdx, expectedNewFieldValue };

  //
  // Field "photo_with_slash_in_subfolder_relative_to_project_path"
  //  - Contains custom photo name expression with subfolder 'custom_photo_name_format'
  //  - Images should be stored inside folder 'media/with_slash' (via default path in the field config)
  //  - Stores paths relative to project path (folder should be part of the field value)
  //
  //  - as a result, image should be stored in 'media/with_slash/custom_photo_name_format/*'
  //

  fieldIdx = 7;
  fieldToTest = controller.formItem( items.at( fieldIdx ) );
  QCOMPARE( fieldToTest->name(), QStringLiteral( "photo_with_slash_in_subfolder_relative_to_project_path" ) );

  originalPath = projectDir + QStringLiteral( "/media/with_slash/image5.jpg" );
  expectedNewPath = projectDir + QStringLiteral( "/media/with_slash/custom_photo_name_format/Survey_1.jpg" );
  expectedNewFieldValue = QStringLiteral( "media/with_slash/custom_photo_name_format/Survey_1.jpg" );

  testCases << testCase{ originalPath, expectedNewPath, fieldIdx, expectedNewFieldValue };

  //
  // Field "photo_with_slash_in_subfolder_relative_to_default_path"
  //  - Contains custom photo name expression with subfolder 'custom_photo_name_format'
  //  - Images should be stored inside folder 'media/with_slash' (via default path in the field config)
  //  - Stores paths relative to default path (folder should not be part of the field value)
  //
  //  - this is kind-of project misconfiguration, the widget is configured to store photos
  //    in 'media/with_slash', but that is overridden by the custom photo name as it includes
  //    a subfolder and the project is configured to store paths relative to default path.
  //    The value in the field will include the photo name format, even though the widget
  //    will look for images inside 'media/with_slash' folder ... plugin should report this.
  //

  fieldIdx = 8;
  fieldToTest = controller.formItem( items.at( fieldIdx ) );
  QCOMPARE( fieldToTest->name(), QStringLiteral( "photo_with_slash_in_subfolder_relative_to_default_path" ) );

  originalPath = projectDir + QStringLiteral( "/media/with_slash/image6.jpg" );
  expectedNewPath = projectDir + QStringLiteral( "/media/with_slash/custom_photo_name_format/Survey_2.jpg" );
  expectedNewFieldValue = QStringLiteral( "custom_photo_name_format/Survey_2.jpg" );

  testCases << testCase{ originalPath, expectedNewPath, fieldIdx, expectedNewFieldValue };

  const QgsFeature f = controller.featureLayerPair().feature();

  for ( const auto &testCaseResult : std::as_const( testCases ) )
  {
    qInfo() << QStringLiteral( "Testing field #%1" ).arg( testCaseResult.fieldIdx );

    QVERIFY( !QFile::exists( testCaseResult.originalPath ) );
    QVERIFY( QFile::exists( testCaseResult.expectedNewPath ) );
    QVERIFY( TestUtils::testExifPositionMetadataExists( testCaseResult.expectedNewPath ) );

    QCOMPARE( f.attribute( testCaseResult.fieldIdx ), testCaseResult.expectedNewFieldValue );
  }
}

void TestAttributeController::testPrefillRelationReferenceField()
{
  QString projectDir = TestUtils::testDataDir() + "/planes";
  QVERIFY( QgsProject::instance()->read( projectDir + "/quickapp_project.qgs" ) );

  QgsVectorLayer *airportsLayer = dynamic_cast<QgsVectorLayer *>(
                                    QgsProject::instance()->mapLayersByName( QStringLiteral( "airports" ) ).at( 0 ) );
  QVERIFY( airportsLayer && airportsLayer->isValid() );

  QgsVectorLayer *towersLayer = dynamic_cast<QgsVectorLayer *>(
                                  QgsProject::instance()->mapLayersByName( QStringLiteral( "airport-towers" ) ).at( 0 ) );
  QVERIFY( towersLayer && towersLayer->isValid() );

  QgsRelation relation = QgsProject::instance()->relationManager()->relation(
                           QStringLiteral( "airport_to_airport_fk_airports_3_fid" ) );
  QVERIFY( relation.isValid() );

  // parent controller holds an existing airports feature
  QgsFeature parentFeature = airportsLayer->getFeature( 1 );
  QVERIFY( parentFeature.isValid() );

  AttributeController parentController;
  parentController.setFeatureLayerPair( FeatureLayerPair( parentFeature, airportsLayer ) );

  // child controller holds a new empty airport-towers feature
  QgsFeature childFeature;
  childFeature.setValid( true );
  childFeature.setFields( towersLayer->fields(), true );

  AttributeController childController;
  childController.setFeatureLayerPair( FeatureLayerPair( childFeature, towersLayer ) );
  childController.setLinkedRelation( relation );
  childController.setParentController( &parentController ); // triggers prefillRelationReferenceField

  // find the airport_fk FormItem in the child controller
  const FormItem *fkItem = nullptr;
  const TabItem *tab = childController.tabItem( 0 );
  QVERIFY( tab );
  for ( const QUuid &id : tab->formItems() )
  {
    const FormItem *item = childController.formItem( id );
    if ( item && item->field().name() == QLatin1String( "airport_fk" ) )
    {
      fkItem = item;
      break;
    }
  }

  // compare that the rawValue is updated after setting the linked relation
  QVERIFY( fkItem );
  QCOMPARE( fkItem->rawValue(), parentFeature.attribute( QStringLiteral( "fid" ) ) );
}

void TestAttributeController::testDefaultValueWithParentFormScope()
{
  /* Test project: project_relations
   * |Layer Main|    has many      |Layer Sub|     has many      |Layer Subsub|
   */
  QString projectDir = TestUtils::testDataDir() + "/project_relations";
  QVERIFY( QgsProject::instance()->read( projectDir + "/proj.qgz" ) );

  QgsVectorLayer *mainLayer = qobject_cast<QgsVectorLayer *>( QgsProject::instance()->mapLayersByName( QStringLiteral( "main" ) ).at( 0 ) );
  QgsVectorLayer *subLayer = qobject_cast<QgsVectorLayer *>( QgsProject::instance()->mapLayersByName( QStringLiteral( "sub" ) ).at( 0 ) );
  QVERIFY( mainLayer && mainLayer->isValid() );
  QVERIFY( subLayer && subLayer->isValid() );

  const QgsRelation mainSubRelation = QgsProject::instance()->relationManager()->relation( QStringLiteral( "sub_c0a8dd_mainFK_main_2ceda_pk" ) );
  QVERIFY( mainSubRelation.isValid() );

  const int nameIndex = subLayer->fields().lookupField( QStringLiteral( "Name" ) );
  subLayer->setDefaultValueDefinition( nameIndex, QgsDefaultValue( QStringLiteral( "current_parent_value('Name')" ) ) );

  AttributeController parentController;
  parentController.setFeatureLayerPair( FeatureLayerPair( mainLayer->getFeature( 1 ), mainLayer ) );

  // new child feature, the relation and parent are assigned after the feature same as in the form
  QgsFeature childFeature( subLayer->fields() );
  childFeature.setValid( true );

  AttributeController childController;
  childController.setFeatureLayerPair( FeatureLayerPair( childFeature, subLayer ) );
  childController.setLinkedRelation( mainSubRelation );
  childController.setParentController( &parentController );

  QCOMPARE( childController.featureLayerPair().feature().attribute( QStringLiteral( "Name" ) ).toString(), QStringLiteral( "First" ) );

  // existing child feature, assigning the parent must not overwrite its stored value with the default
  AttributeController existingChildController;
  existingChildController.setFeatureLayerPair( FeatureLayerPair( subLayer->getFeature( 9 ), subLayer ) );
  existingChildController.setParentController( &parentController );

  QCOMPARE( existingChildController.featureLayerPair().feature().attribute( QStringLiteral( "Name" ) ).toString(), QStringLiteral( "SubFirst" ) );
}

void TestAttributeController::testParentFeatureLayerPair()
{
  /* Test project: project_relations
   * |Layer Main|    has many      |Layer Sub|     has many      |Layer Subsub|
   * Existing children get the form they were opened from as parent controller,
   * it is used as parent only if the child references it
   */
  QString projectDir = TestUtils::testDataDir() + "/project_relations";
  QVERIFY( QgsProject::instance()->read( projectDir + "/proj.qgz" ) );

  QgsVectorLayer *mainLayer = qobject_cast<QgsVectorLayer *>( QgsProject::instance()->mapLayersByName( QStringLiteral( "main" ) ).at( 0 ) );
  QgsVectorLayer *subLayer = qobject_cast<QgsVectorLayer *>( QgsProject::instance()->mapLayersByName( QStringLiteral( "sub" ) ).at( 0 ) );
  QVERIFY( mainLayer && mainLayer->isValid() );
  QVERIFY( subLayer && subLayer->isValid() );

  subLayer->addExpressionField( QStringLiteral( "current_parent_value('Name')" ), QgsField( QStringLiteral( "parentName" ), QMetaType::Type::QString ) );

  const QgsFeature mainFeature = mainLayer->getFeature( 1 );
  const QgsFeature subFeature = subLayer->getFeature( 9 );
  QVERIFY( mainFeature.isValid() );
  QVERIFY( subFeature.isValid() );

  AttributeController mainController;
  mainController.setFeatureLayerPair( FeatureLayerPair( mainFeature, mainLayer ) );

  // no parent controller, e.g. child opened from the map
  {
    AttributeController controller;
    controller.setFeatureLayerPair( FeatureLayerPair( subFeature, subLayer ) );

    QVERIFY( !controller.parentFeatureLayerPair().layer() );
  }

  // existing child opened from its parent
  {
    AttributeController controller;
    controller.setFeatureLayerPair( FeatureLayerPair( subFeature, subLayer ) );
    controller.setParentController( &mainController );

    QCOMPARE( controller.parentFeatureLayerPair().layer(), mainLayer );
    QCOMPARE( controller.featureLayerPair().feature().attribute( QStringLiteral( "parentName" ) ).toString(), QStringLiteral( "First" ) );
  }

  // existing child opened from a feature it does not reference
  {
    QgsFeature otherMainFeature( mainLayer->fields() );
    otherMainFeature.setAttribute( QStringLiteral( "pk" ), QStringLiteral( "{00000000-0000-0000-0000-000000000000}" ) );
    otherMainFeature.setValid( true );

    AttributeController otherMainController;
    otherMainController.setFeatureLayerPair( FeatureLayerPair( otherMainFeature, mainLayer ) );

    AttributeController controller;
    controller.setFeatureLayerPair( FeatureLayerPair( subFeature, subLayer ) );
    controller.setParentController( &otherMainController );

    QVERIFY( !controller.parentFeatureLayerPair().layer() );
  }

  // parent opened from its child via relation reference
  {
    AttributeController subController;
    subController.setFeatureLayerPair( FeatureLayerPair( subFeature, subLayer ) );

    AttributeController controller;
    controller.setFeatureLayerPair( FeatureLayerPair( mainFeature, mainLayer ) );
    controller.setParentController( &subController );

    QVERIFY( !controller.parentFeatureLayerPair().layer() );
  }

  // more relations to the same parent layer, the one whose foreign key matches is used
  QgsRelation secondRelation;
  secondRelation.setId( QStringLiteral( "sub_name_main_name" ) );
  secondRelation.setReferencingLayer( subLayer->id() );
  secondRelation.setReferencedLayer( mainLayer->id() );
  secondRelation.addFieldPair( QStringLiteral( "Name" ), QStringLiteral( "Name" ) );
  QVERIFY( secondRelation.isValid() );
  QgsProject::instance()->relationManager()->addRelation( secondRelation );

  {
    AttributeController controller;
    controller.setFeatureLayerPair( FeatureLayerPair( subFeature, subLayer ) );
    controller.setParentController( &mainController );

    QCOMPARE( controller.parentFeatureLayerPair().layer(), mainLayer );
  }
}

void TestAttributeController::testNullNumericFieldCanBeSetToZeroThroughModel()
{
  QString projectDir = TestUtils::testDataDir() + "/expressions";
  QString projectName = "project.qgz";

  QVERIFY( QgsProject::instance()->read( projectDir + "/" + projectName ) );

  QgsMapLayer *layer = QgsProject::instance()->mapLayersByName( QStringLiteral( "survey" ) ).at( 0 );
  QgsVectorLayer *surveyLayer = static_cast<QgsVectorLayer *>( layer );

  QVERIFY( surveyLayer && surveyLayer->isValid() );

  const int num1FieldIndex = surveyLayer->fields().indexFromName( QStringLiteral( "num1" ) );
  QVERIFY( num1FieldIndex >= 0 );
  const QgsField num1Field = surveyLayer->fields().at( num1FieldIndex );

  // Simulate an EXISTING feature whose num1 field is NULL, as it would come back from a
  // provider like GeoPackage/OGR: a typed-but-null QVariant, not a plain invalid QVariant()
  // (which is instead what a brand new, not-yet-saved feature gets - see QgsVectorLayerUtils::createFeatures()).
  QgsFeature feat;
  feat.setValid( true );
  feat.setFields( surveyLayer->fields(), true );
  feat.setAttribute( num1FieldIndex, QgsVariantUtils::createNullVariant( num1Field.type() ) );

  FeatureLayerPair pair( feat, surveyLayer );

  AttributeController controller;
  controller.setFeatureLayerPair( pair );

  const TabItem *tab = controller.tabItem( 0 );
  const QVector<QUuid> items = tab->formItems();

  const FormItem *num1Item = nullptr;
  for ( const QUuid &id : items )
  {
    const FormItem *item = controller.formItem( id );
    if ( item && item->field().name() == QLatin1String( "num1" ) )
    {
      num1Item = item;
      break;
    }
  }
  QVERIFY( num1Item );
  QVERIFY( num1Item->rawValue().isNull() );

  AttributeFormProxyModel *proxyModel = controller.attributeFormProxyModelForTab( 0 );
  QVERIFY( proxyModel );
  AttributeFormModel *formModel = qobject_cast<AttributeFormModel *>( proxyModel->sourceModel() );
  QVERIFY( formModel );

  const int row = items.indexOf( num1Item->id() );
  QVERIFY( row >= 0 );
  const QModelIndex modelIndex = formModel->index( row, 0 );

  // This is exactly what MMFormPage.qml does on a keystroke: model.AttributeValue = newVal
  const bool updated = formModel->setData( modelIndex, QVariant( QStringLiteral( "0" ) ), AttributeFormModel::AttributeValue );
  QVERIFY2( updated, "setData() must not silently swallow a NULL -> \"0\" edit (see https://github.com/MerginMaps/mobile/issues/2999)" );

  QCOMPARE( controller.featureLayerPair().feature().attribute( num1FieldIndex ), QVariant( 0.0 ) );
  QCOMPARE( num1Item->rawValue().isNull(), false );
}
