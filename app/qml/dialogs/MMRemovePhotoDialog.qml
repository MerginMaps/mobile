/***************************************************************************
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 2 of the License, or     *
 *   (at your option) any later version.                                   *
 *                                                                         *
 ***************************************************************************/

import QtQuick

MMRemoveFileDialog {
  id: root

  signal deleteImage()
  signal unlinkImage()

  property string imagePath

  title: qsTr( "Delete photo?" )
  description: root.offerUnlinkOption ? qsTr( "Would you like to delete or unlink the photo? Deleting removes the photo from your project entirely, while unlinking keeps the photo in your project but removes it from this specific feature." ) : qsTr( "Would you like to delete the photo?" )

  primaryButton.text: qsTr( "Delete photo" )
  secondaryButton.text: qsTr( "Unlink photo" )

  onPrimaryButtonClicked: root.deleteImage()
  onSecondaryButtonClicked: root.unlinkImage()
}
