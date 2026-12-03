/***************************************************************************
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 2 of the License, or     *
 *   (at your option) any later version.                                   *
 *                                                                         *
 ***************************************************************************/

#include "featuredraftutils.h"
#include "coreutils.h"

#include <QSettings>
#include <QJsonDocument>
#include <QJsonArray>

const QString QSETTINGS_DRAFTS_GROUP_NAME = QStringLiteral( "featureDrafts" );

void FeatureDraftUtils::saveDraft( const QString &projectId, const FeatureDraft &draft )
{
  QSettings settings;
  settings.beginGroup( CoreUtils::QSETTINGS_APP_GROUP_NAME );
  settings.setValue( settingsKey( projectId ), QJsonDocument( toJson( draft ) ).toJson( QJsonDocument::Compact ) );
  settings.endGroup();

  // explicit flush - a draft must survive a crash, not just a normal exit
  settings.sync();
}

FeatureDraft FeatureDraftUtils::loadDraft( const QString &projectId )
{
  QSettings settings;
  settings.beginGroup( CoreUtils::QSETTINGS_APP_GROUP_NAME );
  const QByteArray raw = settings.value( settingsKey( projectId ) ).toByteArray();
  settings.endGroup();

  if ( raw.isEmpty() )
  {
    return {};
  }

  return fromJson( QJsonDocument::fromJson( raw ).object() );
}

void FeatureDraftUtils::clearDraft( const QString &projectId )
{
  QSettings settings;
  settings.beginGroup( CoreUtils::QSETTINGS_APP_GROUP_NAME );
  settings.remove( settingsKey( projectId ) );
  settings.endGroup();
  settings.sync();
}

QString FeatureDraftUtils::settingsKey( const QString &projectId )
{
  return QSETTINGS_DRAFTS_GROUP_NAME + "/" + projectId;
}

QJsonObject FeatureDraftUtils::toJson( const FeatureDraft &draft )
{
  QJsonObject json;
  json[ QStringLiteral( "layerId" ) ] = draft.layerId;
  QString stage;
  switch ( draft.stage )
  {
    case FeatureDraftStage::DraftStage::GeometryCapture:
      stage = QStringLiteral( "geometryCapture" );
      break;
    case FeatureDraftStage::DraftStage::GeometryEdit:
      stage = QStringLiteral( "geometryEdit" );
      break;
    case FeatureDraftStage::DraftStage::AttributeForm:
      stage = QStringLiteral( "attributeForm" );
      break;
  }
  json[ QStringLiteral( "stage" ) ] = stage;
  json[ QStringLiteral( "timestamp" ) ] = draft.timestamp.toString( Qt::ISODate );

  if ( !draft.geometry.isNull() )
  {
    json[ QStringLiteral( "geometry" ) ] = draft.geometry.asWkt();
  }

  if ( draft.isExistingFeature() )
  {
    json[ QStringLiteral( "featureId" ) ] = QJsonValue( draft.featureId );
  }

  QJsonArray attributes;
  for ( const FeatureDraftAttribute &attribute : draft.attributes )
  {
    QJsonObject attributeJson;
    attributeJson[ QStringLiteral( "name" ) ] = attribute.name;
    attributeJson[ QStringLiteral( "type" ) ] = attribute.typeName;
    attributeJson[ QStringLiteral( "value" ) ] = QJsonValue::fromVariant( attribute.value );
    attributes.append( attributeJson );
  }
  json[ QStringLiteral( "attributes" ) ] = attributes;

  return json;
}

FeatureDraft FeatureDraftUtils::fromJson( const QJsonObject &json )
{
  if ( json.isEmpty() )
  {
    return {};
  }

  FeatureDraft draft;
  draft.layerId = json.value( QStringLiteral( "layerId" ) ).toString();
  const QString stage = json.value( QStringLiteral( "stage" ) ).toString();
  if ( stage == QLatin1String( "geometryCapture" ) )
  {
    draft.stage = FeatureDraftStage::DraftStage::GeometryCapture;
  }
  else if ( stage == QLatin1String( "geometryEdit" ) )
  {
    draft.stage = FeatureDraftStage::DraftStage::GeometryEdit;
  }
  else
  {
    draft.stage = FeatureDraftStage::DraftStage::AttributeForm;
  }
  draft.timestamp = QDateTime::fromString( json.value( QStringLiteral( "timestamp" ) ).toString(), Qt::ISODate );

  const QString wkt = json.value( QStringLiteral( "geometry" ) ).toString();
  if ( !wkt.isEmpty() )
  {
    draft.geometry = QgsGeometry::fromWkt( wkt );
  }

  if ( json.contains( QStringLiteral( "featureId" ) ) )
  {
    draft.featureId = json.value( QStringLiteral( "featureId" ) ).toVariant().toLongLong();
  }

  const QJsonArray attributes = json.value( QStringLiteral( "attributes" ) ).toArray();
  for ( const auto &attributeValue : attributes )
  {
    const QJsonObject attributeJson = attributeValue.toObject();
    draft.attributes.append(
    {
      attributeJson.value( QStringLiteral( "name" ) ).toString(),
      attributeJson.value( QStringLiteral( "type" ) ).toString(),
      attributeJson.value( QStringLiteral( "value" ) ).toVariant()
    } );
  }

  return draft;
}
