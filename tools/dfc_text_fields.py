"""What the Proxmark3 tools need to know about .dfc text."""

import re


def parse_dfc(text):
    """The fields of a credential by name."""
    fields = {}
    for line in text.splitlines():
        name, separator, value = line.strip().partition(":")
        if separator:
            fields[name.strip()] = value.strip()
    return fields


def hexclean(value):
    return re.sub(r"[^0-9A-Fa-f]", "", value or "").upper()


def key_type(key_settings_2, key_hex):
    """The Proxmark3 name of an application's key type.

    The top two bits of the settings name AES and 3K3DES. Without them the length
    of the key tells DES from 2K3DES.
    """
    crypto = key_settings_2 & 0xC0
    if crypto == 0x80:
        return "aes"
    if crypto == 0x40 or len(key_hex) == 48:
        return "3tdea"
    return "2tdea" if len(key_hex) == 32 else "des"
