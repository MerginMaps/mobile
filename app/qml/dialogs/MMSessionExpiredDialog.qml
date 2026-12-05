/***************************************************************************
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 2 of the License, or     *
 *   (at your option) any later version.                                   *
 *                                                                         *
 ***************************************************************************/

import QtQuick

import "../components"

MMDrawerDialog {
  id: root

  signal signInRequested()

  imageSource: __style.noPermissionsImage
  title: qsTr( "Please log in again" )
  description: qsTr( "Your password was changed. Log in with your new password." )
  primaryButton.text: qsTr( "Log in" )
  secondaryButton.text: qsTr( "Log in later" )

  onPrimaryButtonClicked: {
    root.signInRequested()
    close()
  }

  onSecondaryButtonClicked: {
    close()
  }
}
