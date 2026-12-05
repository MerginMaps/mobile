/***************************************************************************
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 2 of the License, or     *
 *   (at your option) any later version.                                   *
 *                                                                         *
 ***************************************************************************/

import QtQuick
import QtMultimedia

import "../../components" as MMComponents
import "../../components/private" as MMPrivateComponents
import "../components/audio" as MMAudioComponents

/*
 * Audio viewer for feature form.
 * Not combined with MMFormAudioEditor so it can be used in the gallery app.
 *
 * Serves as a base class for MMFormAudioEditor.
 */

MMPrivateComponents.MMBaseInput {
  id: root

  property string audioUrl: ""
  property string fileName: ""
  property bool hasRecordCapability: true
  property bool playbackEnabled: true // false while any field records

  property bool hasActiveRecording: false // recording or paused
  property bool isPaused: false
  property real recordingDuration: 0 // milliseconds

  property alias audioState: audioStateGroup.state

  signal recordClicked()
  signal chooseFromDeviceClicked()
  signal pauseRecordingClicked()
  signal resumeRecordingClicked()
  signal stopRecordingClicked()
  signal rerecordClicked()
  signal trashClicked()

  StateGroup {
    id: audioStateGroup

    states: [
      State {
        name: "valid"
      },
      State {
        name: "notSet"
      },
      State {
        name: "notAvailable"
      }
    ]

    state: "notSet"
  }

  inputContent: Rectangle {
    width: parent.width
    height: {
      if ( root.hasActiveRecording ) {
        return recordingView.implicitHeight
      }
      if ( audioStateGroup.state === "notSet" ) {
        return __style.row160
      }
      return playerView.implicitHeight
    }

    color: __style.polarColor
    radius: __style.radius20

    MMAudioComponents.MMAudioAttachment {
      width: parent.width
      height: parent.height

      visible: !root.hasActiveRecording && audioStateGroup.state === "notSet"
      enabled: root.editState === "enabled"

      hasRecordCapability: root.hasRecordCapability

      onRecordClicked: root.recordClicked()
      onChooseFromDeviceClicked: root.chooseFromDeviceClicked()
    }

    Column {
      id: recordingView

      width: parent.width
      padding: __style.margin20
      spacing: __style.spacing12

      visible: root.hasActiveRecording

      Row {
        anchors.horizontalCenter: parent.horizontalCenter
        height: __style.icon24 // so the card does not jump on pause
        spacing: __style.spacing10

        MMAudioComponents.MMRecordingMarks {
          anchors.verticalCenter: parent.verticalCenter

          spacing: parent.spacing
          isPaused: root.isPaused
        }

        MMComponents.MMIcon {
          anchors.verticalCenter: parent.verticalCenter

          visible: root.isPaused

          source: __style.pauseIcon
          color: __style.earthColor
        }

        MMComponents.MMText {
          anchors.verticalCenter: parent.verticalCenter

          font: __style.t3
          color: root.isPaused ? __style.earthColor : __style.forestColor
          text: {
            const time = __inputUtils.formatDuration( root.recordingDuration, true )
            return root.isPaused ? qsTr( "Paused %1" ).arg( time ) : time
          }
        }
      }

      Row {
        id: recordingButtons

        width: parent.width - 2 * parent.padding
        spacing: __style.spacing12

        MMComponents.MMButton {
          width: internal.recordingButtonWidth

          text: root.isPaused ? qsTr( "Resume" ) : qsTr( "Pause" )
          iconSourceLeft: root.isPaused ? __style.playIcon : __style.pauseIcon

          bgndColor: root.isPaused ? __style.grassColor : __style.lightGreenColor
          bgndColorHover: root.isPaused ? __style.forestColor : __style.mediumGreenColor
          fontColorHover: root.isPaused ? __style.grassColor : __style.forestColor
          iconColorHover: root.isPaused ? __style.grassColor : __style.forestColor

          onClicked: {
            if ( root.isPaused ) {
              root.resumeRecordingClicked()
            }
            else {
              root.pauseRecordingClicked()
            }
          }
        }

        MMComponents.MMButton {
          width: internal.recordingButtonWidth

          text: qsTr( "Stop" )
          iconSourceLeft: __style.stopFilledIcon

          fontColor: __style.grapeColor
          iconColor: __style.grapeColor
          bgndColor: __style.negativeColor
          fontColorHover: __style.negativeColor
          iconColorHover: __style.negativeColor
          bgndColorHover: __style.grapeColor

          onClicked: root.stopRecordingClicked()
        }
      }
    }

    Column {
      id: playerView

      width: parent.width
      padding: __style.margin20
      spacing: __style.spacing12

      visible: !root.hasActiveRecording && audioStateGroup.state !== "notSet"

      Row {
        width: parent.width - 2 * parent.padding
        spacing: __style.spacing12

        MMComponents.MMRoundButton {
          id: playButton

          anchors.verticalCenter: parent.verticalCenter

          enabled: audioStateGroup.state === "valid" && root.playbackEnabled

          bgndColor: __style.grassColor
          iconColor: __style.forestColor
          iconSource: player.playbackState === MediaPlayer.PlayingState ? __style.pauseIcon : __style.playIcon

          onClicked: {
            if ( player.playbackState === MediaPlayer.PlayingState ) {
              player.pause()
            }
            else {
              player.play()
            }
          }
        }

        Item {
          anchors.verticalCenter: parent.verticalCenter

          width: parent.width - playButton.width - parent.spacing
          height: __style.row40

          MMComponents.MMProgressBar {
            anchors.verticalCenter: parent.verticalCenter

            height: __style.margin4

            position: player.duration > 0 ? player.position / player.duration : 0
            color: __style.mediumGreenColor
            progressColor: __style.forestColor
          }

          MouseArea {
            anchors.fill: parent
            enabled: player.seekable && root.playbackEnabled

            onClicked: function( mouse ) {
              player.position = player.duration * Math.max( 0, Math.min( 1, mouse.x / width ) )
            }
          }
        }
      }

      Row {
        width: parent.width - 2 * parent.padding
        spacing: __style.spacing12

        Column {
          anchors.verticalCenter: parent.verticalCenter

          width: parent.width - ( actionButtons.visible ? actionButtons.width + parent.spacing : 0 )

          MMComponents.MMText {
            width: parent.width

            font: __style.p6
            color: __style.forestColor
            text: player.duration > 0 ? __inputUtils.formatDuration( player.position, false ) + " / " + __inputUtils.formatDuration( player.duration, false ) : ""
          }

          MMComponents.MMText {
            width: parent.width

            font: __style.p6
            color: __style.nightColor
            text: root.fileName

            elide: Text.ElideMiddle
          }
        }

        // same buttons as the photo field
        Row {
          id: actionButtons

          anchors.verticalCenter: parent.verticalCenter

          spacing: __style.spacing12

          visible: root.editState === "enabled"

          MMComponents.MMRoundButton {
            visible: root.hasRecordCapability

            bgndColor: __style.lightGreenColor
            iconSource: __style.reRecordIcon
            iconColor: __style.forestColor

            onClicked: root.rerecordClicked()
          }

          MMComponents.MMRoundButton {
            bgndColor: __style.negativeColor
            iconSource: __style.deleteIcon
            iconColor: __style.grapeColor

            onClicked: root.trashClicked()
          }
        }
      }
    }
  }

  MediaPlayer {
    id: player

    // no file while recording, on iOS loading or unloading a player changes the audio session and breaks the recording
    source: audioStateGroup.state === "valid" && root.playbackEnabled ? root.audioUrl : ""
    audioOutput: AudioOutput {}

    onErrorOccurred: function( error, errorString ) {
      __inputUtils.log( "Audio playback", "Could not play " + root.audioUrl + ": " + errorString )
    }
  }

  QtObject {
    id: internal

    property real recordingButtonWidth: ( recordingButtons.width - recordingButtons.spacing ) / 2
  }
}
