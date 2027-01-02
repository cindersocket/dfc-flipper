#!/usr/bin/env python3
"""Regression checks for the Save Name buffer and format-string boundaries."""

from pathlib import Path
import unittest


ROOT = Path(__file__).resolve().parents[1]


class SaveNameSecurityTests(unittest.TestCase):
    def test_ui_buffer_matches_credential_name_capacity(self):
        header = (ROOT / "dfc_i.h").read_text()
        self.assertIn("char text_store[DFC_FILE_NAME_MAX_LENGTH + 1];", header)

    def test_loaded_name_is_copied_as_literal_text(self):
        save_name = (ROOT / "scenes" / "dfc_scene_save_name.c").read_text()
        app = (ROOT / "dfc.c").read_text()
        self.assertIn(
            "strlcpy(dfc->text_store, dfc->credential_name, sizeof(dfc->text_store));",
            save_name,
        )
        self.assertNotIn("vsnprintf(dfc->text_store", save_name)
        self.assertNotIn("vsnprintf(dfc->text_store", app)

    def test_save_uses_destination_capacity(self):
        source = (ROOT / "scenes" / "dfc_scene_save_name.c").read_text()
        self.assertIn("sizeof(dfc->credential_name)", source)
        self.assertNotIn("strlen(dfc->text_store) + 1", source)

    def test_reader_allocation_failures_stop_cleanly(self):
        source = (ROOT / "reader_plugin/dfc_reader_plugin.c").read_text()
        self.assertIn("if(!reader) return false;", source)

    def test_keys_are_cleared_before_free(self):
        reader = (ROOT / "reader_plugin/dfc_reader_plugin.c").read_text()
        memory = (ROOT / "dfc_memory.h").read_text()
        host = (ROOT / "dfc_card_host.c").read_text()
        self.assertIn("dfc_discard(reader, sizeof(*reader));", reader)
        self.assertRegex(memory, r"(?s)memset\(data, 0, size\);.*asm.*free\(data\);")
        # The octets of the file as soon as the card is made of them, and the card.
        self.assertIn("dfc_discard(data, length);", host)
        self.assertIn("dfc_discard(host->card, host->size);", host)
        engine = (ROOT / "card_plugin/dfc_card_desfire.c").read_text()
        self.assertIn("dfc_discard(card, sizeof(*card));", engine)


if __name__ == "__main__":
    unittest.main()
