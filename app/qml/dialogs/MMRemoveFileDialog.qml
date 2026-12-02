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

// shared look of the dialogs that delete or unlink a file of a field, the texts are set per file type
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
