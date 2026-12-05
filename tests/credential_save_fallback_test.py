#!/usr/bin/env python3
"""Saving falls back to the binary encoding when the text cannot be produced.

A big multi-application credential cannot always be rendered as text on the lean
build (no heap for the codec plugin or the whole-file buffer, or over 16 KiB). The
save path must then write the compact binary (.dfcb) instead of failing.
"""

from pathlib import Path
import unittest


ROOT = Path(__file__).resolve().parents[1]


class CredentialSaveFallbackTests(unittest.TestCase):
    def setUp(self):
        self.source = (ROOT / "dfc_credential_storage.c").read_text()
        self.write_file = self._slice(
            "static bool dfc_credential_write_file(", "\nbool dfc_credential_save("
        )
        self.write_text = self._slice(
            "static bool dfc_credential_write_text_file(",
            "static bool dfc_credential_write_binary_file(",
        )

    def _slice(self, start: str, end: str) -> str:
        return self.source.split(start, 1)[1].split(end, 1)[0]

    def test_save_tries_text_then_binary(self):
        self.assertIn("dfc_credential_write_text_file(credential", self.write_file)
        self.assertIn("dfc_credential_write_binary_file(credential", self.write_file)

    def test_binary_fallback_uses_der_encoder(self):
        binary = self._slice(
            "static bool dfc_credential_write_binary_file(",
            "static bool dfc_credential_write_file(",
        )
        self.assertIn("dfc_der_encoded_size(credential", binary)
        self.assertIn("dfc_der_encode(credential", binary)

    def test_fallback_writes_a_dfcb_path(self):
        self.assertIn("DFC_BINARY_EXTENSION", self.write_file)
        self.assertIn("furi_string_set(path, binary_path)", self.write_file)

    def test_text_writer_defers_the_error_to_the_caller(self):
        # The text attempt must not pop the "Can not save" dialog itself, or the
        # binary fallback would never run.
        self.assertNotIn("dialog_message_show_storage_error", self.write_text)
        self.assertIn("dialog_message_show_storage_error", self.write_file)


if __name__ == "__main__":
    unittest.main()
