/*
 * Copyright (C) 2015 Christophe Chapuis <chris.chapuis@gmail.com>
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

pragma Singleton

import QtQuick 2.0
import LunaNext.Common 0.1

import "key_constants.js" as DesignConstants

QtObject {
    // set from keyboard
    property bool isLandscape: false
    property string keyboardSizeChoice: maliit_input_method.keyboardSize
    property real keyWidth: 5 // arbitrary value, will be overwritten when KeyPad computes the ideal key width
    property bool extendedKeysShown: false
    property bool isShiftKeyPressed: false
    property string currentShiftState: "NORMAL"  // can be "NORMAL", "SHIFTED" or "CAPSLOCK"
    property string currentAltState: "NORMAL"    // the orange key: "NORMAL", "ALT" (next key) or "ALTLOCK"
    property string currentSymbolState: "CHARACTER" // can be "CHARACTER" or "SYMBOL"
    property string currentAlternativeLayout: maliit_input_method.keyboardLayout === "LuneOS" ? "" : maliit_input_method.keyboardLayout

    // keyboard-wide signals
    signal showExtendedKeys(variant keysExtendedModel, Item keyItem);
    signal showKeyboardSizeMenu(Item keyItem);
    signal showLanguagesMenu(Item keyItem);
    signal showAlternativeLayoutsMenu(Item keyItem);
    //! The key beside the symbol key, held: this language's layouts and the other languages.
    signal showLanguageKeyMenu(Item keyItem);
    //! The same key, tapped.
    signal showEmojiPanel();
    signal hideCurrentPopover();

    signal shiftedKeySent();

    // internal helper
    property string formFactor: Settings.tabletUi ? "tablet" : "phone";

    /*!
     * Which Pre layout is showing: "orange", "white", or "" for none.
     * KeyboardContainer sets it from the layout file it actually loaded, so a
     * Pre layout picked for a language or form factor that has none - which
     * falls back to that language's stock layout - does not get the Pre look.
     */
    property string preVariant: ""
    //! The Palm Pre look: glossy black caps, bold white capitals, a dark candidate bar.
    readonly property bool preStyle: preVariant !== "" && formFactor === "phone"
    //! Key into key_constants.js's per-style tables.
    readonly property string styleKey: preStyle ? "pre" : formFactor
    //! Directory under images/ the keyboard's own artwork comes from.
    readonly property string imageDir: preStyle ? "phone-pre" : formFactor
    //! Colour of a key's printed alternate, the orange key and the Sym page's digits.
    readonly property color preAccentColor: DesignConstants.preAccentColor[preVariant === "white" ? "white" : "orange"]

    // UI design values (taken from key_constants.js)
    property real keyMargins: DesignConstants.keyMargins;
    property real keyHeight: DesignConstants.keyHeightRatio[keyboardSizeChoices.indexOf(keyboardSizeChoice)].ratio * DesignConstants.keyHeight[formFactor + (isLandscape ? "Landscape" : "Portrait")];
    
    property real numKeyWidthRatio: DesignConstants.numKeyWidthRatio[keyboardSizeChoices.indexOf(keyboardSizeChoice)].ratio;
    property real topRowKeyHeightRatio: DesignConstants.topRowKeyHeightRatio[keyboardSizeChoices.indexOf(keyboardSizeChoice)].ratio;
        
    property variant keyboardSizeChoices: DesignConstants.keyHeightRatio.map(function(obj) {return obj.name});

    /* Key height in pixels. keyHeight itself is in grid units; mixing the two was
       the reason the glyph offsets below drifted. */
    property real keyHeightPx: Units.gu(keyHeight);

    /* Tablet: start from the fixed cap, then clamp to half the key height so a short
       key still fits its glyph, exactly as drawKeyCap does.
       Phone: scale the reference glyph by how our key height compares to the
       reference's, since the phone keyboard has no size setting to clamp against. */
    function __capped(gu) {
        /* drawKeyCap takes 4px off the bottom of the key before it measures it. */
        return Math.min(Units.gu(gu), Math.floor((keyHeightPx - Units.gu(0.4) + 1) / 2));
    }
    function __scaled(px) {
        return keyHeightPx * px / DesignConstants.phoneRefKeyHeight;
    }
    readonly property bool __tablet: formFactor === "tablet"

    /*! How much larger than its own pixels the tablet artwork is drawn. The key
        backgrounds and the symbols on the function keys were drawn for the
        TouchPad, where a grid unit is 10px; the reference never scaled them
        because it only ever ran there. Everything else on the keyboard is sized in
        grid units, so on a denser screen the artwork has to grow by the same
        factor or the gaps between keys, their corners and their symbols all stay
        TouchPad-sized on keys that did not. */
    readonly property real artScale: __tablet ? Units.gu(1) / 10 : 1

    /*! Scale for a symbol on a tablet's function key. */
    readonly property real iconScale: artScale

    /*! Pixels of the key artwork, per side, that hang over the key's own cell. */
    readonly property real keyArtTrim: __tablet
        ? DesignConstants.tabletKeyArtTrim[keyboardSizeChoices.indexOf(keyboardSizeChoice)]
        : (keyboardSizeChoice === "XS" ? Units.gu(0.20) : -Units.gu(keyMargins))

    /*! Height of the whole tablet panel, keys and the strip above them. */
    readonly property real tabletPanelHeightPx: Math.floor(
        DesignConstants.keyHeightRatio[keyboardSizeChoices.indexOf(keyboardSizeChoice)].ratio
        * DesignConstants.tabletPanelHeight * Units.gu(1))

    /*! m_keyboardTopPading: what the five key rows leave of that panel, 4 to 6px
        on a TouchPad. Worked out from the standard rows rather than from the pad
        on screen, so a layout with shorter rows - the thumb keyboard - keeps the
        same strip above it and does not get the rest of the panel as well. */
    readonly property real tabletTopMarginPx: Math.max(0,
        tabletPanelHeightPx - keyHeightPx * (4 + topRowKeyHeightRatio))

    /* The Pre layouts print a big capital with its alternate beside it, so
       their glyph is capped by the key's width as well: the keyboard sizes
       only make keys taller, and scaled by height alone the larger sizes ran
       the pair off the sides of the key. */
    function __preFitted(px) {
        return Math.min(__scaled(px), keyWidth * DesignConstants.preGlyphWidthRatio);
    }

    property real charFontPx: __tablet ? __capped(DesignConstants.tabletCharFontCap)
                                       : preStyle ? __preFitted(DesignConstants.preCharFontPx)
                                                  : __scaled(DesignConstants.phoneCharFontPx);
    property real dualFontPx: __tablet ? __capped(DesignConstants.tabletDualFontCap)
                                       : preStyle ? __preFitted(DesignConstants.preDualFontPx)
                                                  : __scaled(DesignConstants.phoneDualFontPx);
    property real labelFontPx: __tablet ? Math.min(dualFontPx, Units.gu(DesignConstants.tabletLabelFontCap))
                                        : __scaled(DesignConstants.phoneLabelFontPx);
    property real elipsisFontPx: __tablet ? Units.gu(DesignConstants.tabletElipsisFontCap)
                                          : __scaled(DesignConstants.phoneElipsisFontPx);
    property real boostFontPx: Units.gu(DesignConstants.boostFontSize);
    property string boostedGlyphs: DesignConstants.boostedGlyphs;

    /* Where the two glyphs sit on a dual-label key. The reference trims 4px off the
       bottom of the key, splits what is left into thirds, puts the alt glyph in the
       top third and the primary in the bottom one - +9px and -14px from the centre
       of a 70px key. The horizontal variant used on the number row splits the key
       into halves instead. */
    /* drawKeyCap renders each glyph into an explicit box rather than centring it on
       a point, which is what keeps a comma off the "..." hint below it: box height is
       a third of the key once 4px is trimmed off the bottom, the alt box starts 10px
       down from the top, and the primary box ends 10px above the trimmed bottom.
       dualPrimaryBottom is what puts our glyph where that puts theirs, measured
       against the reference's own drawing: a Text centres its line box, drawText
       the glyph's bounding rect, and the two differ by 3px at this size. */
    property real dualBoxHeight: (keyHeightPx - (__tablet ? Units.gu(0.4) : __scaled(4))) / 3;
    property real dualAltTop: __tablet ? Units.gu(1.0) : __scaled(10);
    property real dualPrimaryBottom: __tablet ? Units.gu(1.7) : __scaled(14);
    property real singleGlyphOffset: __tablet ? -Units.gu(0.2) : -__scaled(2);
    /* Side by side, the two boxes are moved down a pixel (location.adjust(4, 1, -5, 1)). */
    property real dualHorizontalOffset: __tablet ? -Units.gu(0.1) : singleGlyphOffset;

    /*! drawKeyCap puts the two glyphs of a key side by side, instead of one above
        the other, once a third of the key is too short for them:
        "if (twoVertical && height / 3 < fontSize - 2) twoHorizontal = true". */
    readonly property bool dualForcedHorizontal: __tablet
        && Math.floor((keyHeight * 10 - 4) / 3) < DesignConstants.tabletDualFontCap * 10 - 2   // in TouchPad pixels

    /*! Distance of the primary and the alternate glyph from the middle of a key
        that shows them side by side. The reference insets the key by 4px on the
        left and 5px on the right, then gives each glyph half of what is left,
        pushed centerOffset pixels away from its own edge: 1px on the number row,
        2px on a key that was forced side by side. */
    function dualPrimaryOffset(keyWidth, forced) {
        return __tablet ? keyWidth * 0.25 - Units.gu(forced ? 0.475 : 0.375) : keyWidth * dualPrimaryFactor;
    }
    function dualAltOffset(keyWidth, forced) {
        return __tablet ? -(keyWidth * 0.25 - Units.gu(forced ? 0.375 : 0.275)) : keyWidth * dualAltFactor;
    }
    property real dualPrimaryFactor: 0.206;
    property real dualAltFactor: -0.217;

    /* The "..." hint sits 9px in from the right and bottom edges. */
    property real elipsisMargin: __tablet ? Units.gu(0.9) : __scaled(9);

    property real popupFontPx: Units.gu(DesignConstants.popupFontCap);
    property real popupFontPxLong: Units.gu(DesignConstants.popupFontCapLong);
    property int popupLongAt: DesignConstants.popupLongAt;
    property real previewFontPx: __scaled(DesignConstants.phonePreviewFontPx);

    function popupGlyphFontPx(text) {
        return (text && text.length >= popupLongAt) ? popupFontPxLong : popupFontPx;
    }

    function glyphFontPx(text, isDual) {
        var size = isDual ? dualFontPx : charFontPx;
        if (text && text.length > 1)
            return labelFontPx;
        if (text && text.length === 1 && boostedGlyphs.indexOf(text) >= 0)
            return size + boostFontPx;
        return size;
    }

    /*! One half of a dual-label key. The half that is not currently active is the
        grey one, and font_size() renders it at 75% of the base size. */
    function dualGlyphFontPx(text, active, horizontal, ownKeyHeight) {
        if (text && text.length > 1)
            return labelFontPx;
        var base = dualFontPx;
        /* The clamp to half the key height is against the key being drawn, and the
           number row is shorter than the rows dualFontPx was clamped for. */
        if (__tablet && ownKeyHeight > 0)
            base = Math.min(base, Math.floor((ownKeyHeight - Units.gu(0.4) + 1) / 2));
        /* "if (inLandscapeOrientation() == false) fontSize -= 1", side by side only */
        if (horizontal && __tablet && !isLandscape)
            base -= Units.gu(0.1);
        if (!active)
            return Math.floor(base * DesignConstants.dimmedGlyphPercent / 100);
        if (text && text.length === 1 && boostedGlyphs.indexOf(text) >= 0)
            return base + boostFontPx;
        return base;
    }

    property color fontStyleColor: DesignConstants.fontStyleColor[styleKey];
    property color annotationStyleColor: DesignConstants.annotationStyleColor[styleKey];
    property color actionStyleColor: DesignConstants.actionStyleColor[styleKey];

    /*! The second draw is skipped when the two colours are the same. */
    function glyphStyle(front, back) {
        return Qt.colorEqual(front, back) ? Text.Normal : Text.Raised;
    }

    property string fontSize: DesignConstants.fontSize[formFactor];
    property string thumbFontSize: DesignConstants.thumbFontSize;
    property string thumbAnnotationFontSize: DesignConstants.thumbAnnotationFontSize;
    property string fontFamily: DesignConstants.fontFamily;
    property color fontColor: DesignConstants.fontColor[styleKey];
    property bool fontBold: DesignConstants.fontBold[styleKey];
    property bool fontBoldAction: DesignConstants.fontBoldAction;

    property string annotationFontSize: DesignConstants.annotationFontSize[formFactor];
    property real annotationMargins: DesignConstants.annotationMargins;
    property color annotationFontColor: DesignConstants.annotationFontColor[styleKey];

    property color magnifierFontColor: DesignConstants.magnifierFontColor[formFactor];
    property color extendedHighLightColor: DesignConstants.extendedHighLightColor[formFactor];
    property color extendedFontColor: DesignConstants.extendedFontColor[formFactor];
    property color greyColor: DesignConstants.greyColor[styleKey];

    /* magnifier */
    property real magnifierHorizontalPadding: DesignConstants.magnifierHorizontalPadding;
    property real magnifierVerticalPadding: DesignConstants.magnifierVerticalPadding;

    /* special keys */
    property real actionKeyPadding: DesignConstants.actionKeyPadding;
    property string smallFontSize: DesignConstants.smallFontSize[formFactor];
    property string xsFontSize: DesignConstants.xsFontSize[formFactor];

    /* extended keys */
    property real popoverTopMargin: DesignConstants.popoverTopMargin;
    property string popoverFontSize: DesignConstants.popoverFontSize[formFactor];
    property string popoverFontSizeLong: DesignConstants.popoverFontSizeLong[formFactor];

    property string imageWhiteKey: DesignConstants.imageWhiteKey[styleKey];
    property string imageWhiteKeyPressed: DesignConstants.imageWhiteKeyPressed[styleKey];
    property string imageBlackKey: DesignConstants.imageBlackKey[styleKey];
    property string imageBlackKeyPressed: DesignConstants.imageBlackKeyPressed[styleKey];
    property string imageGreyKey: DesignConstants.imageGreyKey[styleKey];
    property string imageGreyKeyPressed: DesignConstants.imageGreyKeyPressed[styleKey];
    property string imagePopover: DesignConstants.imagePopover[formFactor];
    property string imagePopupKey: DesignConstants.imagePopupKey[formFactor];
    property string imagePopupKeyPressed: DesignConstants.imagePopupKeyPressed[formFactor];

    property string imagePopupBgLeft: DesignConstants.imagePopupBgLeft[formFactor];
    property string imagePopupBgBetween: DesignConstants.imagePopupBgBetween[formFactor];
    property string imagePopupBgCaret: DesignConstants.imagePopupBgCaret[formFactor];
    property string imagePopupBgRight: DesignConstants.imagePopupBgRight[formFactor];

    property string imageShiftKey: DesignConstants.imageShiftKey[styleKey];
    property string imageShiftKeyPressed: DesignConstants.imageShiftKeyPressed[styleKey];
    property string imageShiftLockKey: DesignConstants.imageShiftLockKey[styleKey];
    property string imageShiftLockKeyPressed: DesignConstants.imageShiftLockKeyPressed[styleKey];
    property string imageSpaceKey: formFactor === "tablet" ? imageWhiteKey : imageBlackKey;
    property string imageSpaceKeyPressed: formFactor === "tablet" ? imageWhiteKeyPressed : imageBlackKeyPressed;

    property real top_margin: DesignConstants.top_margin;   // phone; the tablet fills tabletPanelHeightPx
    property real bottom_margin: DesignConstants.bottom_margin;
    property real wordribbonHeight: DesignConstants.wordribbonHeight;
}
