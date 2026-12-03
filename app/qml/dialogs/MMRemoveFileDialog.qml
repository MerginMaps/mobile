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

// shared by the photo and audio remove dialogs
MMDrawerDialog {
  id: root

  property bool offerUnlinkOption: true

  imageSource: __style.negativeMMSymbolImage

  primaryButton {
    fontColor: __style.grapeColor
    bgndColor: __style.negativeColor
    fontColorHover: __style.negativeColor
    bgndColorHover: __style.grapeColor
  }

  secondaryButton {
    visible: root.offerUnlinkOption

    fontColor: __style.grapeColor
    fontColorHover: __style.negativeColor
  }
}
