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
    //! Returns TRUE if the feature has at least one child linked to it by a composition relation
    static bool hasCompositionChildren( QgsVectorLayer *layer, QgsFeatureId fid );

    //! Commits every layer in \a handledLayers other than \a layer itself, rolling all back if one is not editable or fails to commit
    static bool commitCascadedChildren( QgsVectorLayer *layer, const QList<QgsVectorLayer *> &handledLayers );

    /**
     * Returns the layers a cascade delete with \a context deleted features from: DeleteContext::handledLayers()
     * and the layers it misses, see https://github.com/qgis/QGIS/issues/68495
     */
    static QList<QgsVectorLayer *> cascadeDeletedLayers( const QgsVectorLayer::DeleteContext &context );

    //! Deletes the children of \a fids from \a layer through every relation; used only when discarding a new feature
    static bool deleteAssociatedChildren( QgsVectorLayer *layer, const QgsFeatureIds &fids );

  private:
    //! Adds the features and, recursively, their children to \a features
    static void collectFeatures( QgsVectorLayer *layer, const QgsFeatureIds &fids, QHash<QgsVectorLayer *, QgsFeatureIds> &features );
};

#endif // FEATURESUTILS_H
