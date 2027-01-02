#!/usr/bin/env python3
"""Exercise the launch-path and ATS policies as compiled C."""

from pathlib import Path
import os
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]

HARNESS = r"""
#include <assert.h>
#include <stdint.h>
#include <string.h>

#include "dfc_credential_policy.h"
#include "dfc_launch_policy.h"

static void test_launch_paths(void) {
    const char* path = dfc_launch_emulate_path(
        "--emulate /ext/apps_data/dfc/cards/card.dfcb");
    assert(path && strcmp(path, "/ext/apps_data/dfc/cards/card.dfcb") == 0);
    assert(dfc_launch_emulate_path("--emulate /ext/apps_data/dfc/card.dfc"));
    assert(dfc_launch_emulate_path("--emulate /ext/apps_data/dfc/card..name.dfc"));

    assert(!dfc_launch_emulate_path(NULL));
    assert(!dfc_launch_emulate_path("--other /ext/apps_data/dfc/card.dfcb"));
    assert(!dfc_launch_emulate_path("--emulate /ext/apps_data/dfc-evil/card.dfcb"));
    assert(!dfc_launch_emulate_path("--emulate /ext/apps_data/dfc/../card.dfcb"));
    assert(!dfc_launch_emulate_path("--emulate /ext/apps_data/dfc/card.txt"));

    assert(dfc_launch_hardware_test_path(
        "--hardware-test /ext/apps_data/dfc/.hardware-test/card.dfcb"));
    assert(!dfc_launch_hardware_test_path(
        "--hardware-test /ext/apps_data/dfc/card.dfcb"));
    assert(!dfc_launch_hardware_test_path(
        "--hardware-test /ext/apps_data/dfc/.hardware-test/card.dfc"));
}

static void test_ats_policy(void) {
    const uint8_t physical_ev3[] = {0x05, 0x65, 0x81, 0x02, 0x80};
    const uint8_t higher_rates[] = {0x06, 0x75, 0x77, 0x81, 0x02, 0x80};
    const uint8_t short_fwt[] = {0x05, 0x65, 0x71, 0x02, 0x80};
    const uint8_t nad[] = {0x05, 0x65, 0x81, 0x03, 0x80};
    const uint8_t wrong_fsci[] = {0x05, 0x64, 0x81, 0x02, 0x80};
    const uint8_t missing_tb[] = {0x03, 0x45, 0x02};
    const uint8_t wrong_length[] = {0x06, 0x65, 0x81, 0x02, 0x80};

    assert(dfc_ats_is_radio_supported(NULL, 0));
    assert(dfc_ats_is_radio_supported(physical_ev3, sizeof(physical_ev3)));
    assert(dfc_ats_is_radio_supported(higher_rates, sizeof(higher_rates)));
    assert(!dfc_ats_is_radio_supported(NULL, 1));
    assert(!dfc_ats_is_radio_supported(short_fwt, sizeof(short_fwt)));
    assert(!dfc_ats_is_radio_supported(nad, sizeof(nad)));
    assert(!dfc_ats_is_radio_supported(wrong_fsci, sizeof(wrong_fsci)));
    assert(!dfc_ats_is_radio_supported(missing_tb, sizeof(missing_tb)));
    assert(!dfc_ats_is_radio_supported(wrong_length, sizeof(wrong_length)));
}

int main(void) {
    test_launch_paths();
    test_ats_policy();
    return 0;
}
"""


class AppPolicyTests(unittest.TestCase):
    def test_compiled_policies(self):
        compiler = os.environ.get("CC", "cc")
        with tempfile.TemporaryDirectory(prefix="dfc-policy-") as tmp:
            temporary = Path(tmp)
            harness = temporary / "app_policy_test.c"
            executable = temporary / "app_policy_test"
            harness.write_text(HARNESS)
            subprocess.run(
                [
                    compiler,
                    "-std=c11",
                    "-Wall",
                    "-Wextra",
                    "-Werror",
                    "-fsanitize=address,undefined",
                    "-fno-sanitize-recover=all",
                    f"-I{ROOT}",
                    f"-I{ROOT / 'card_plugin'}",
                    str(ROOT / "card_plugin/dfc_credential_policy.c"),
                    str(ROOT / "dfc_launch_policy.c"),
                    str(harness),
                    "-o",
                    str(executable),
                ],
                check=True,
            )
            subprocess.run([str(executable)], check=True)


if __name__ == "__main__":
    unittest.main()
