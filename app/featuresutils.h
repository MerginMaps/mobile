/***************************************************************************
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 2 of the License, or     *
 *   (at your option) any later version.                                   *
 *                                                                         *
 ***************************************************************************/

#ifndef FEATURESUTILS_H
#define FEATURESUTILS_H

#include <QHash>
#include <QList>

#include "qgsfeatureid.h"
#include "qgsvectorlayer.h"

/**
 * Finds and deletes child features linked to parent features by the relations of the layer's project
 */
class FeaturesUtils
{
  public:
    //! Commits every layer in \a layers, rolling back the ones that fail. Returns TRUE if all were committed
    static bool commitLayers( const QList<QgsVectorLayer *> &layers );

    /**
     * Returns the layers a cascade delete from \a layer with \a context deleted features from, \a layer last:
     * DeleteContext::handledLayers() and the layers it misses, see https://github.com/qgis/QGIS/issues/68495
     */
    static QList<QgsVectorLayer *> getLayers( QgsVectorLayer *layer, const QgsVectorLayer::DeleteContext &context );

    //! Deletes the feature \a fid from \a layer and its children through every relation, then commits all edited layers; used only when discarding a new feature
    static bool deleteFeatureAndAssociatedChildren( QgsVectorLayer *layer, QgsFeatureId fid );

  private:
    //! Adds the features and, recursively, their children to \a features
    static void collectChildFeatures( QgsVectorLayer *layer, const QgsFeatureIds &fids, QHash<QgsVectorLayer *, QgsFeatureIds> &features );
};

#endif // FEATURESUTILS_H
