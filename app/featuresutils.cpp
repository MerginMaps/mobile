/***************************************************************************
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 2 of the License, or     *
 *   (at your option) any later version.                                   *
 *                                                                         *
 ***************************************************************************/

#include "featuresutils.h"
#include "coreutils.h"

#include "qgsproject.h"
#include "qgsrelationmanager.h"
#include "qgsvectorlayer.h"

bool FeaturesUtils::commitLayers( const QList<QgsVectorLayer *> &layers )
{
  bool committed = true;
  for ( QgsVectorLayer *layer : layers )
  {
    if ( !layer )
    {
      continue;
    }

    // QGIS silently ignores a failed startEditing() on a child layer, so its features were not deleted
    if ( !layer->isEditable() )
    {
      CoreUtils::log( QStringLiteral( "Delete features" ), QStringLiteral( "Could not start editing layer %1" ).arg( layer->name() ) );
      committed = false;
      continue;
    }

    if ( !layer->commitChanges() )
    {
      CoreUtils::log( QStringLiteral( "Delete features" ), QStringLiteral( "Failed to commit changes of layer %1:\n%2" )
                      .arg( layer->name(), layer->commitErrors().join( QLatin1Char( '\n' ) ) ) );
      layer->rollBack();
      committed = false;
    }
  }

  return committed;
}

QList<QgsVectorLayer *> FeaturesUtils::getLayers( QgsVectorLayer *layer, const QgsVectorLayer::DeleteContext &context )
{
  QList<QgsVectorLayer *> layers = context.handledLayers( false );

  // QGIS lists a layer only if it is the parent of a relation, so the last layers of the cascade are missing,
  // see https://github.com/qgis/QGIS/issues/68495. Their parents are listed, so add their edited composition children.
  // TODO: remove once the QGIS version we build against has the fix
  if ( context.project )
  {
    const QList<QgsVectorLayer *> handledLayers = layers;
    for ( QgsVectorLayer *handledLayer : handledLayers )
    {
      const QList<QgsRelation> relations = context.project->relationManager()->referencedRelations( handledLayer );
      for ( const QgsRelation &relation : relations )
      {
        QgsVectorLayer *childLayer = relation.referencingLayer();
        if ( relation.strength() == Qgis::RelationshipStrength::Composition && childLayer &&
             childLayer->isModified() && !layers.contains( childLayer ) )
        {
          layers << childLayer;
        }
      }
    }
  }

  // the layer is listed only if it is the parent of a relation, commit it after its children
  if ( layer )
  {
    layers.removeAll( layer );
    layers << layer;
  }

  return layers;
}

bool FeaturesUtils::deleteFeatureAndAssociatedChildren( QgsVectorLayer *layer, const QgsFeatureId fid )
{
  if ( !layer )
  {
    return false;
  }

  QHash<QgsVectorLayer *, QgsFeatureIds> features;
  collectChildFeatures( layer, { fid }, features );

  // delete from all layers before committing any of them, so a failed deletion changes nothing
  QList<QgsVectorLayer *> editedLayers;
  bool deleted = true;
  const QList<QgsVectorLayer *> layers = features.keys();
  for ( QgsVectorLayer *layerToEdit : layers )
  {
    if ( !layerToEdit->isEditable() && !layerToEdit->startEditing() )
    {
      CoreUtils::log( QStringLiteral( "Delete linked features" ), QStringLiteral( "Could not start editing layer %1" ).arg( layerToEdit->name() ) );
      deleted = false;
      break;
    }

    editedLayers << layerToEdit;

    if ( !layerToEdit->deleteFeatures( features.value( layerToEdit ) ) )
    {
      CoreUtils::log( QStringLiteral( "Delete linked features" ), QStringLiteral( "Could not delete features from layer %1" ).arg( layerToEdit->name() ) );
      deleted = false;
      break;
    }
  }

  if ( !deleted )
  {
    for ( QgsVectorLayer *editedLayer : std::as_const( editedLayers ) )
    {
      editedLayer->rollBack();
    }
    return false;
  }

  // commit the parent after its children
  editedLayers.removeAll( layer );
  editedLayers << layer;
  return commitLayers( editedLayers );
}

void FeaturesUtils::collectChildFeatures( QgsVectorLayer *layer, const QgsFeatureIds &fids, QHash<QgsVectorLayer *, QgsFeatureIds> &features )
{
  if ( !layer )
  {
    return;
  }

  // skipping already collected features also stops cyclic relations
  const QgsFeatureIds newFids = fids - features.value( layer );
  if ( newFids.isEmpty() )
  {
    return;
  }

  features[layer].unite( newFids );

  if ( !layer->project() )
  {
    return;
  }

  const QList<QgsRelation> relations = layer->project()->relationManager()->referencedRelations( layer );
  for ( const QgsRelation &relation : relations )
  {
    QgsVectorLayer *childLayer = relation.referencingLayer();
    if ( !childLayer )
    {
      continue;
    }

    QgsFeatureIds childFids;
    // the child request needs only the referenced fields of the parent
    QgsFeatureRequest parentRequest = QgsFeatureRequest().setFilterFids( newFids );
    parentRequest.setFlags( Qgis::FeatureRequestFlag::NoGeometry ).setSubsetOfAttributes( relation.referencedFields() );

    QgsFeatureIterator parentIt = layer->getFeatures( parentRequest );
    QgsFeature parent;
    while ( parentIt.nextFeature( parent ) )
    {
      QgsFeatureRequest childRequest = relation.getRelatedFeaturesRequest( parent );
      childRequest.setFlags( Qgis::FeatureRequestFlag::NoGeometry ).setNoAttributes();

      QgsFeatureIterator childIt = childLayer->getFeatures( childRequest );
      QgsFeature child;
      while ( childIt.nextFeature( child ) )
      {
        childFids.insert( child.id() );
      }
    }

    collectChildFeatures( childLayer, childFids, features );
  }
}
