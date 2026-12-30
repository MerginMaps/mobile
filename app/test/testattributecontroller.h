/***************************************************************************
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 2 of the License, or     *
 *   (at your option) any later version.                                   *
 *                                                                         *
 ***************************************************************************/
#ifndef TESTATTRIBUTECONTROLLER_H
#define TESTATTRIBUTECONTROLLER_H

#include <QObject>

class TestAttributeController: public QObject
{
    Q_OBJECT
  private slots:
    void init(); // will be called before each testfunction is executed.
    void cleanup(); // will be called after every testfunction.

    void noFields();
    void twoFieldsAutoLayout();
    void twoTabsDragAndDropLayout();
    void twoGroupsDragAndDropLayout();
    void tabsAndFieldsMixed();
    void testValidationMessages();
    void testExpressions();
    void testRawValue();
    void testFieldsOutsideForm();
    void testPhotoRenaming();

    //! A reused photo must be renamed with the new feature's own expression value, not the old one
    void testPhotoReuseRenamesWithFreshExpressionValue();

    //! Saving the same feature twice must not rename an already-renamed photo again
    void testPhotoRenamingNotRepeatedOnResave();

    //! Reusing a photo must create an independent file, not just copy the path string
    void testReusedPhotoIsIndependentFile();

    //! A reused photo must end up in the folder resolved from the new feature's values
    void testReusedPhotoFollowsPathExpression();

    //! A collision suffix must be inserted before the real extension, even if the name has a dot
    void testPhotoRenamingCollisionWithDotInName();
    void testHtmlAndTextWidgets();
    void testVirtualFields();

    /**
     * Test that if any photo sketches exist, saving form will save them to original photo. Specifically test
     * the sketches play nicely with renaming expressions and metadata gets copied too.
     */
    void testPhotoSketchingSave();

    /**
     * Test that prefillRelationReferenceField sets the rawValue of the FK field in the child controller
     * to the parent feature's referenced field value (FID).
     */
    void testPrefillRelationReferenceField();

    //! Default value using current_parent_value() must be evaluated once the parent controller is assigned, only for a new feature
    void testDefaultValueWithParentFormScope();
    void testParentFeatureLayerPair();

    //! A NULL numeric field must be settable to 0 through the model
    void testNullNumericFieldCanBeSetToZeroThroughModel();
};

#endif // TESTATTRIBUTECONTROLLER_H
