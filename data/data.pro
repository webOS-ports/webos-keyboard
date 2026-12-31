include(../config.pri)

TARGET = dummy
TEMPLATE = lib

styles.path = $${LUNEOS_KEYBOARD_DATA_DIR}
styles.files = styles

# Per-device physical keyboard profiles; see hwkeyboard/README.md.
hwkeyboard.path = $${LUNEOS_KEYBOARD_DATA_DIR}
hwkeyboard.files = hwkeyboard

# The Pre Keyboard's emoji page, and the emoji it offers for words.
# See pre/README.md for where it comes from and its licence.
pre.path = $${LUNEOS_KEYBOARD_DATA_DIR}
pre.files = pre

# What each language writes with an apostrophe, for autocorrect (CorrectionData).
# Made by tools/build_correction.py; see plugins/CORPORA.md for source and licence.
correction.path = $${LUNEOS_KEYBOARD_DATA_DIR}
correction.files = correction

INSTALLS += styles hwkeyboard pre correction

# Predictive T9's word lists ($${LUNEOS_KEYBOARD_DATA_DIR}/t9/<language>.t9)
# are not made here: only a phone with a telephone keypad uses them, so they
# are a package of their own, built from tools/hunspell2t9.py by its own
# recipe (webos-keyboard-t9-dictionaries) for such machines alone. The
# keyboard runs without them, multi-tap only.
