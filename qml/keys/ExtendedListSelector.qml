/*
 * Copyright 2013 Canonical Ltd.
 * Copyright (C) 2015 Christophe Chapuis <chris.chapuis@gmail.com>
 * Copyright (C) 2015 Herman van Hazendonk <github.com@herrie.org>
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation; version 3.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

import QtQuick 2.0

import keys 1.0
import LunaNext.Common 0.1

Item {
    id: popover
    enabled: false
    visible: enabled

    /* The reference's popup (setExtendedKeys() and the paint code after it),
       in its own pixels times __s: 80x60 cells, 11 to their left, 10 to their
       right and 10 above, a frame 90 high for one line and 60 more for each
       further one, overlapping the key by 10, and its first cell centred on the
       key unless that takes the frame off the keyboard. The pointer is the one
       part that always stays on the key's centre. For the tablet, that is: a
       phone's keyboard is the Pre Keyboard, and the layouts of ours that remain
       for one keep the popup they had. */
    readonly property bool __ref: UI.formFactor === "tablet"
    readonly property real __s: __ref ? Units.gu(1) / 10 : 1
    readonly property real __pointerX: Math.floor(anchorPoint.x + currentlyAssignedKeyWidth / 2)

    y: __ref ? Math.floor(anchorPoint.y - popoverBackground.height + 10 * __s)
             : anchorPoint.y - (popoverBackground.height - 8)
    // Kept on screen: a wide popup (the language list) anchored to a key near
    // the edge would otherwise run off it.
    x: Math.max(0, Math.min((keyPad ? keyPad.width : width) - popoverBackground.width,
                            __ref ? Math.floor(__pointerX - (40 + 11) * __s)
                                  : isOnLeftSideOfScreen ? (anchorPoint.x) : (anchorPoint.x+currentlyAssignedKeyWidth-popoverBackground.width)))

    width: popoverBackground.width
    height: popoverBackground.height

    property variant extendedListModel
    property Item currentlyAssignedKey

    property int keyHeight: __ref ? Math.round(60 * __s) : Units.gu(6.3)
    property int keyWidth: __ref ? Math.round(80 * __s) : Units.gu(8.0)

    property Item keyPad

    property bool isOnLeftSideOfScreen: anchorPoint.x < (keyPad.width/2)

    property int currentlyAssignedKeyParentY: currentlyAssignedKey ? currentlyAssignedKey.parent.y : 0
    property int currentlyAssignedKeyX: currentlyAssignedKey ? currentlyAssignedKey.x : 0
    property int currentlyAssignedKeyY: currentlyAssignedKey ? currentlyAssignedKey.y : 0
    property int currentlyAssignedKeyWidth: currentlyAssignedKey ? currentlyAssignedKey.width : 0

    /* cPopupSingleLineMax: up to five entries stay on one line, more break into two.
       We were wrapping at four, so a five-entry popup came out two rows deep. */
    readonly property int maxKeysOnOneLine: 5
    /* Never more per line than fit across the keyboard inside the popup's own
       borders. Two lines were the most there ever were, so a long list - the
       languages, seventeen of them - ran off the side of the screen; it now
       takes as many lines as it needs. */
    readonly property int maxKeysPerLine: Math.max(1, Math.floor(((keyPad ? keyPad.width : 0) - (__ref ? 21 * __s : 2 * 21)) / keyWidth))
    property int keysPerLine: Math.max(1, Math.min(maxKeysPerLine,
                                                   keyRepeater.count > maxKeysOnOneLine ? Math.ceil(keyRepeater.count / 2)
                                                                                        : keyRepeater.count))
    property int numberOfLines: Math.max(1, Math.ceil(keyRepeater.count / keysPerLine))

    onCurrentlyAssignedKeyXChanged: if(currentlyAssignedKey) __repositionPopoverTo(currentlyAssignedKey);
    onCurrentlyAssignedKeyYChanged: if(currentlyAssignedKey) __repositionPopoverTo(currentlyAssignedKey)
    onCurrentlyAssignedKeyParentYChanged: if(currentlyAssignedKey) __repositionPopoverTo(currentlyAssignedKey);

    onCurrentlyAssignedKeyChanged:
    {
        if (currentlyAssignedKey == null)
            return;

        __repositionPopoverTo(currentlyAssignedKey);
    }

    /* Only an open popover is part of the panel's mask. A closed one still has
       a geometry - its default place at the top left, at its smallest - and
       there are four of these in KeyPad, all writing the same rectangle: a
       closed one masked a 148x8 strip at the top of the panel, which the
       compositor then reported to the application as the keyboard when
       nothing else was on screen. */
    function __updatePopoverRect() {
        if (!visible)
            return;
        var newPopoverRect = keyPad.mapToItem(fullScreenItem, x, y, width, height);
        maliit_geometry.popoverRect = Qt.rect(newPopoverRect.x, newPopoverRect.y, newPopoverRect.width, newPopoverRect.height);
    }
    onXChanged: __updatePopoverRect();
    onYChanged: __updatePopoverRect();
    onWidthChanged: __updatePopoverRect();
    onHeightChanged: __updatePopoverRect();
    onVisibleChanged: {
        if (visible)
            __updatePopoverRect();
        else
            maliit_geometry.popoverRect = Qt.rect(0, 0, 0, 0);
    }

    signal itemSelected(string modelData);
    signal extendedListDismissed();

    ///
    // Item gets repositioned above the currently active key on keyboard.
    // extended keys area will center on top of this
    property point anchorPoint: "0,0"

    Item {
        id: popoverBackground

        width: __ref ? popover.keyWidth * popover.keysPerLine + Math.round(21 * __s)
                     : Math.max(popover.keyWidth * popover.keysPerLine, rowOfKeys.width + 10*2)
        height: (__ref ? Math.round(30 * __s) : Units.gu(3.0)) + numberOfLines * popover.keyHeight

        /* The art in its own pixels, scaled as a whole, so its borders and the
           pointer grow with everything else. */
        Item {
            id: art
            width: parent.width / __s
            height: parent.height / __s
            scale: __s
            transformOrigin: Item.TopLeft

            // where the 33 wide pointer slice starts: its middle on the key's
            readonly property real pointerLeft: !__ref ? (popover.isOnLeftSideOfScreen ? 21 + 8 : width - 21 - 8 - 33)
                                                : Math.max(21, Math.min(width - 21 - 33,
                                                  Math.round((popover.__pointerX - popover.x) / __s - 16.5)))

            BorderImage {
                source: UI.imagePopupBgLeft
                border {left: 21; top: 21; bottom: 36;}
                height: parent.height
                width: 21
            }
            BorderImage {
                source: UI.imagePopupBgBetween
                border {top: 21; bottom: 36;}
                x: 21
                height: parent.height
                width: art.pointerLeft - 21
            }
            BorderImage {
                source: UI.imagePopupBgCaret
                border {top: 21; bottom: 36;}
                x: art.pointerLeft
                height: parent.height
                width: 33
            }
            BorderImage {
                source: UI.imagePopupBgBetween
                border {top: 21; bottom: 36;}
                x: art.pointerLeft + 33
                height: parent.height
                width: art.width - 21 - x
            }
            BorderImage {
                source: UI.imagePopupBgRight
                border {right: 21; top: 21; bottom: 36;}
                x: art.width - 21
                height: parent.height
                width: 21
            }
        }
    }

    Flow {
        id: rowOfKeys
        x: __ref ? Math.round(11 * __s) : (popoverBackground.width - width) / 2
        y: __ref ? Math.round(10 * __s) : (popoverBackground.height - height) / 2 - 5
        width: popover.keysPerLine * popover.keyWidth

        Repeater {
            id: keyRepeater
            model: extendedListModel

            Item {
                id: key

                property alias commitStr: textCell.text
                property bool highlight: popupKeyPressArea.isPressed

                height: popupKeyImage.height
                width: popupKeyImage.width
                Image
                {
                    anchors.centerIn: parent
                    id: popupKeyImage
                    source: UI.imagePopupKey
                    width: popover.keyWidth
                    height: popover.keyHeight
                }

                Text {
                    id: textCell
                    // the reference centres it in the cell less 3 across and 2 down
                    anchors.centerIn: parent
                    anchors.horizontalCenterOffset: __ref ? -1.5 * __s : 0
                    anchors.verticalCenterOffset: __ref ? -1 * __s : Units.gu(-0.15)
                    text: modelData
                    // a layout's name five letters long ("Thumb") ran over the cell's edges
                    width: __ref ? popover.keyWidth - 12 * __s : undefined
                    horizontalAlignment: Text.AlignHCenter
                    fontSizeMode: __ref ? Text.HorizontalFit : Text.FixedSize
                    minimumPixelSize: Math.round(10 * __s)
                    font.family: UI.fontFamily
                    font.pixelSize: UI.popupGlyphFontPx(text)
                    font.bold: false //UI.fontBold
                    color: key.highlight ? UI.extendedHighLightColor : UI.extendedFontColor
                }

                PressArea {
                    id: popupKeyPressArea
                    anchors.fill: parent
                    compatibleWithPopover: true

                    onKeyReleased: {
                        if (maliit_input_method.useAudioFeedback)
                            audioFeedback.play();

                        popover.itemSelected(modelData);

                        if (UI.currentShiftState === "SHIFTED" && UI.currentSymbolState === "CHARACTERS")
                            UI.currentShiftState = "NORMAL"
                    }
                }

            }
        }
    }

    MultiTouchKeyArea {
        id: popoverTouchArea
        anchors.fill: rowOfKeys
        z: 3

        keyRootItem: rowOfKeys

        onPressOnNoKeyArea: closePopover();
    }

    function __repositionPopoverTo(item)
    {
        // item.parent is a row
        var row = item.parent;
        var point = keyPad.mapFromItem(row, item.x, item.y)

        anchorPoint.x = point.x
        anchorPoint.y = point.y
    }

    function __restoreAssignedKey()
    {
        currentlyAssignedKey.state = "NORMAL"
    }

    function closePopover()
    {
        extendedListModel = null;
        popover.enabled = false;
        popover.extendedListDismissed();
    }
}
