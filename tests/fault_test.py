#!/usr/bin/env python3
"""Run the whole app on this computer with sanitizers, and make everything that can
fail do so, one failure per run. faults/fault_sim.c stands in for the firmware.

    python3 tests/fault_test.py            report every finding
    DFC_FAULT_VERBOSE=1 ...                also list what only firmware can refuse
"""

from concurrent.futures import ThreadPoolExecutor
import contextlib
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
from app_build import HOST, ROOT, app_sources, apps, core_sources  # noqa: E402


FAULTS = ROOT / "tests/faults"
BLANKS = ROOT / "files/blank"
EXAMPLES = ROOT / "examples/blank_cards"
DATA = "/ext/apps_data/dfc"
WORKERS = os.cpu_count() or 4
INCLUDES = [
    FAULTS / "include",
    HOST / "include",
    ROOT / "lib/dfc-core/src",
    ROOT / "lib/dfc-core/port",
    ROOT / "lib/tiny-crypto-c/src",
    ROOT,
]
ROAMS = int(os.environ.get("DFC_FAULT_ROAMS", "600"))
# The development link needs a core that has its line half.
HAS_LOOPBACK = (ROOT / "lib/dfc-core/src/dfc_loopback_line.c").exists()


@contextlib.contextmanager
def loopback_build():
    """The manifest as DFC_LOOPBACK=1 reads it, without changing what other tests see."""
    before = os.environ.get("DFC_LOOPBACK")
    if HAS_LOOPBACK:
        os.environ["DFC_LOOPBACK"] = "1"
    else:
        os.environ.pop("DFC_LOOPBACK", None)
    try:
        yield
    finally:
        os.environ.pop("DFC_LOOPBACK", None)
        if before is not None:
            os.environ["DFC_LOOPBACK"] = before


# Reading the manifest walks the tree, too slow to do for every run.
with loopback_build():
    APPS = apps()
PLUGINS = [name for name in APPS if name != "dfc"]
WRITES = ["rf E0 80", "rf 02 CA 01 02 03 0F 81"]  # Changes a card that needs no key


def compile_all(work, defines, sources, extra):
    compiler = os.environ.get("CC", "cc")
    options = ["-std=gnu17", "-O1", "-g", "-w", "-fPIC", "-fsanitize=address,undefined"]
    options += ["-fno-sanitize-recover=all", "-ffunction-sections", "-D_GNU_SOURCE"]
    options += ["-fno-omit-frame-pointer"]
    options += [f"-I{directory}" for directory in INCLUDES]
    options += [f"-D{name}={value}" for name, value in defines]
    options += ["-include", str(FAULTS / "include/sim_extra.h")]
    objects = []

    def one(item):
        index, source = item
        output = work / f"{index}.o"
        forced = []
        if source != FAULTS / "fault_sim.c":
            forced = ["-include", str(FAULTS / "include/fault_alloc.h")]
        if source.name == "furi_string.c":
            forced.insert(0, "-DSIM_NO_NOTES")
        subprocess.run(
            [compiler, *options, *forced, *extra, "-c", str(source), "-o", str(output)], check=True
        )
        return str(output)

    with ThreadPoolExecutor(WORKERS) as pool:
        objects = list(pool.map(one, enumerate(sources)))
    return compiler, options, objects


def build_app(out):
    app = APPS["dfc"]
    mac = sys.platform == "darwin"
    dead = "-Wl,-dead_strip" if mac else "-Wl,--gc-sections"
    with tempfile.TemporaryDirectory() as temporary:
        sources = [
            FAULTS / "fault_sim.c",
            HOST / "furi_string.c",
            *app_sources("dfc"),  # fbt reads "*.c" through the folders
            *sorted((ROOT / "scenes").glob("*.c")),
            *core_sources("dfc"),
        ]
        compiler, options, objects = compile_all(Path(temporary), app.cdefines, sources, [])
        export = "-Wl,-export_dynamic" if mac else "-rdynamic"
        libraries = [] if mac else ["-ldl"]
        subprocess.run(
            [compiler, *options, export, *objects, *libraries, "-o", str(out / "fault_sim")],
            check=True,
        )
    for name, plugin in APPS.items():
        if name == "dfc":
            continue
        with tempfile.TemporaryDirectory() as temporary:
            sources = list(dict.fromkeys([*app_sources(name), *core_sources(name)]))
            # The sanitizer's bookkeeping of constants does not survive a library that is
            # unloaded and loaded again, which the app does all the time.
            clang = "clang" in subprocess.run(
                [os.environ.get("CC", "cc"), "--version"], capture_output=True, text=True
            ).stdout
            extra = ["-mllvm", "-asan-globals=0"] if clang else ["--param", "asan-globals=0"]
            compiler, options, objects = compile_all(
                Path(temporary), plugin.cdefines, sources, extra
            )
            shared = ["-shared", "-Wl,-undefined,dynamic_lookup"] if mac else ["-shared"]
            subprocess.run(
                [compiler, *options, *extra, *shared, dead, *objects, "-o", str(out / f"{name}.so")],
                check=True,
            )


def blanks():
    """(name in the menu, name of the file without blank- and .dfcb)"""
    catalog = (ROOT / "dfc_card_catalog.c").read_text()
    return re.findall(r'\{"([^"]+)", "blank/blank-([^"]+)\.dfcb"\}', catalog)


def scenarios(title, kind):
    """Name, launch argument and the steps of a user and a reader."""
    make = ["menu Credential Type", f"menu {title}"]
    change = ["menu NFC Emulate", *WRITES, "fieldoff", "back"]
    found = [
        ("blank", None, make + ["menu Info", "back", "menu NFC Emulate", "fieldoff", "back",
                                "menu Save", "text copy", "timeout", "menu About", "back"]),
    ]
    for name in ("card.dfcb", "card.dfc"):
        load = ["menu Load", f"select data/{name}"]
        found.append(
            (f"load {name}", None, load + ["menu Info", "back", "menu Save Copy", "text second",
                                           "timeout", *load, "menu Delete", "button right",
                                           "timeout"])
        )
    load = ["menu Load", "select data/card.dfc"]
    found += [
        ("save a changed blank", None, make + change + ["menu Save", "text made", "timeout"]),
        ("discard a change", None, load + change + ["menu Discard", "menu NFC Emulate",
                                                    "back"]),
        ("update the file", None, load + change + ["menu Update File", "timeout"]),
        ("save a changed copy", None, load + change + ["menu Save Copy", "text third",
                                                       "timeout"]),
    ]
    # No card comes, then one that the reader can not read, twice.
    found.append(
        ("read a card", None, load + ["menu Read Card", "back", "menu Read Card", "present",
                                      "button left", "present", "back", "menu Info", "back",
                                      "menu NFC Emulate", "fieldoff", "back"])
    )
    emulate = [*WRITES, "fieldoff", "back", "menu Update File", "timeout"]
    found += [
        ("--emulate", f"--emulate {DATA}/card.dfc", emulate),
        ("--hardware-test", f"--hardware-test {DATA}/.hardware-test/card.dfcb", emulate),
    ]
    if HAS_LOOPBACK:
        lines = ["types", f"blank {kind}", "info", "select", f"save {DATA}/made.dfc",
                 f"save {DATA}/made.dfcb", "close", f"open {DATA}/made.dfc", "info", "select",
                 "dump", "close", f"open {DATA}/card.dfcb"]
        found.append(("loopback", "--loopback", [f"cli {line}" for line in lines]))
    return found


class Run:
    def __init__(self, build, kind, argument, steps, fail_at=0, exit_after=None, extra=(),
                 card=None):
        with tempfile.TemporaryDirectory(prefix="dfc-run-") as temporary:
            sandbox = Path(temporary)
            data = sandbox / "data"
            (data / ".hardware-test").mkdir(parents=True)
            shutil.copy(card or BLANKS / f"blank-{kind}.dfcb", data / "card.dfcb")
            shutil.copy(BLANKS / f"blank-{kind}.dfcb", data / ".hardware-test/card.dfcb")
            shutil.copy(EXAMPLES / f"blank-{kind}.dfc", data / "card.dfc")
            (sandbox / "assets").mkdir()
            (sandbox / "assets/blank").symlink_to(BLANKS)
            (sandbox / "assets/about.txt").symlink_to(ROOT / "files/about.txt")
            (sandbox / "assets/icons").symlink_to(ROOT / "files/icons")
            (sandbox / "assets/plugins").mkdir()
            for name in PLUGINS:
                (sandbox / f"assets/plugins/{name}.fal").touch()
            (sandbox / "script").write_text("".join(f"{step}\n" for step in steps))
            environment = dict(os.environ, SIM_FAIL_AT=str(fail_at), **dict(extra))
            environment["ASAN_OPTIONS"] = "detect_leaks=0:abort_on_error=0"
            if exit_after is not None:
                environment["SIM_EXIT_AFTER"] = str(exit_after)
            command = [build / "fault_sim", build, sandbox, sandbox / "script"]
            if argument:
                command.append(argument)
            process = subprocess.run(
                command, env=environment, capture_output=True, text=True, errors="replace",
                timeout=60,
            )
            self.code = process.returncode
            self.out = process.stdout
            self.errors = process.stderr
            self.files = sorted(
                (str(path.relative_to(data)), path.read_bytes())
                for path in data.rglob("*")
                # Measurements of a hardware test, which may be missing without harm.
                if path.is_file() and path.name != "profile.csv"
            )
        done = re.search(r"^DONE calls=(\d+) steps=(\d+) skipped=(\d+) reported=(\d+)", self.out,
                         re.M)
        self.calls, self.steps, self.skipped, self.reported = (
            map(int, done.groups()) if done else (0, 0, 0, 0)
        )

    def worth_failing(self):
        """The first and second time each place asks. A loop asks the same over and over."""
        times = {}
        found = []
        for number, place in re.findall(r"^SITE (\d+) (.*)", self.out, re.M):
            times[place] = times.get(place, 0) + 1
            if times[place] <= 2:
                found.append(int(number))
        return found

    def effects(self):
        kept = [line for line in self.out.splitlines() if line.startswith(("CLI ", "DIALOG "))]
        return (kept, self.skipped, self.files)

    def what(self):
        injected = re.search(r"^INJECT (.*)", self.out, re.M)
        return injected.group(1) if injected else "nothing"

    def crash(self):
        """In a line or two, how the run ended."""
        if self.code == 3:
            return "; ".join(line[8:] for line in self.out.splitlines()
                             if line.startswith("PROBLEM "))
        lines = [line for line in self.errors.splitlines()
                 if re.search(r"ERROR: |SUMMARY|Assertion|runtime error|free of|closed more", line)]
        frames = [line.strip() for line in self.errors.splitlines()
                  if re.match(r"\s*#\d+ .*(\.c):\d+", line)]
        ours = [frame.split(" in ", 1)[-1] for frame in frames if "fault_sim.c" not in frame]
        return " | ".join((lines[:2] or [f"exit {self.code}"]) + ours[:4])


class FaultTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temporary = tempfile.TemporaryDirectory(prefix="dfc-faults-")
        cls.build = Path(cls.temporary.name)
        with loopback_build():
            build_app(cls.build)

    @classmethod
    def tearDownClass(cls):
        cls.temporary.cleanup()

    def test_the_app_survives_every_failure_and_every_exit(self):
        jobs = [(title, kind, *scenario) for title, kind in blanks()
                for scenario in scenarios(title, kind)]
        findings = {}
        allocations = set()
        count = 0

        def note(finding, where):
            findings.setdefault(finding, []).append(where)

        with ThreadPoolExecutor(WORKERS) as pool:
            def plain(job):
                return Run(self.build, job[1], job[3], job[4])

            baselines = list(pool.map(plain, jobs))
            sweeps = []
            for job, base in zip(jobs, baselines):
                _, kind, name, argument, steps = job
                allocations.update(re.findall(r"^ALLOC (.*)", base.out, re.M))
                if base.code:
                    note(base.crash(), f"{kind}, {name}")
                    continue
                if base.skipped:
                    note("the script does not fit the screens: "
                         + " / ".join(re.findall(r"^SKIP (.*)", base.out, re.M)),
                         f"{kind}, {name}")
                sweeps += [(job, base, fail_at, None) for fail_at in base.worth_failing()]
                # And everything from there on, as when the card is pulled out. One card
                # will do, as the code is the same for all.
                if job[1] == "ev3-8k":
                    sweeps += [(job, base, fail_at, "on") for fail_at in base.worth_failing()]
                sweeps += [(job, base, 0, after) for after in range(base.steps)]

            def swept(sweep):
                job, base, fail_at, after = sweep
                if after == "on":
                    return Run(self.build, job[1], job[3], job[4], fail_at,
                               extra={"SIM_FAIL_ON": "1"}.items())
                return Run(self.build, job[1], job[3], job[4], fail_at, after)

            for (job, base, fail_at, after), run in zip(sweeps, pool.map(swept, sweeps)):
                count += 1
                allocations.update(re.findall(r"^ALLOC (.*)", run.out, re.M))
                where = f"{job[1]}, {job[2]}, " + (
                    f"failure {fail_at}{' and all after' if after else ''}"
                    if fail_at else f"app closed after step {after}"
                )
                if run.code:
                    note((f"{run.what()} fails: " if fail_at else "app closed: ") + run.crash(),
                         where)
                elif fail_at and not run.reported and run.effects() != base.effects():
                    note(f"{run.what()} fails and nothing says so", where)

        print(f"\n{len(baselines) + count} runs, {len(findings)} finding(s)", file=sys.stderr)
        if os.environ.get("DFC_FAULT_VERBOSE"):
            print("Allocated with a card open, where firmware can only stop the device:",
                  *sorted(allocations), sep="\n  ", file=sys.stderr)
        report = "".join(
            f"\n- {finding}\n    {len(where)} run(s), first: {where[0]}"
            for finding, where in findings.items()
        )
        self.assertFalse(findings, report)

    def test_a_user_who_does_anything_while_things_fail(self):
        kinds = [kind for _, kind in blanks()]
        steps = ["back", "text copy", "text card", "timeout", "button left", "button right",
                 "select data/card.dfcb", "select data/card.dfc", "select data/copy.dfc",
                 "rf E0 80", "rf 02 CA 01 02 03 0F 81", "rf C2",
                 "fieldoff", "wake 52"]

        def roam(seed):
            rate = (0, 10, 100)[seed % 3]
            return Run(self.build, kinds[seed % len(kinds)], None, steps, exit_after=120,
                       extra={"SIM_SEED": str(seed), "SIM_FAIL_RATE": str(rate)}.items())

        findings = {}
        with ThreadPoolExecutor(WORKERS) as pool:
            for seed, run in zip(range(1, ROAMS + 1), pool.map(roam, range(1, ROAMS + 1))):
                if run.code:
                    findings.setdefault(run.crash(), []).append(seed)
        self.assertFalse(findings, "".join(
            f"\n- {finding}\n    {len(seeds)} run(s), first: seed {seeds[0]}"
            for finding, seeds in findings.items()
        ))

    def test_a_card_gets_the_smallest_build_that_takes_it(self):
        steps = ["menu Load", "select data/card.dfcb", "menu Info", "back", "menu NFC Emulate",
                 "fieldoff", "back"]
        for kind, card, loaded in (
            ("ev1-2k", None, ["dfc_codec_desfire_ev1", "dfc_card_desfire_ev1"]),
            ("ev2-4k", None, ["dfc_codec_desfire", "dfc_card_desfire"]),
            ("ev3-8k", None, ["dfc_codec_desfire", "dfc_card_desfire"]),
            # A static signature, a virtual card and more: only the last build has them.
            ("ev3-8k", ROOT / "tests/fixtures/every-feature.dfcb",
             ["dfc_codec_desfire", "dfc_codec_desfire_full", "dfc_card_desfire_full"]),
        ):
            with self.subTest(kind, card=card):
                run = Run(self.build, kind, None, steps, card=card)
                self.assertEqual((run.code, run.skipped), (0, 0), run.crash())
                self.assertEqual(re.findall(r"^PLUGIN (.*)", run.out, re.M), loaded)

    def test_the_static_analyzer_has_nothing_to_say(self):
        clang = shutil.which("clang")
        if not clang:
            self.skipTest("needs clang")

        def analyze(item):
            app, source = item
            command = [clang, "--analyze", "-Xclang", "-analyzer-output=text", "-std=gnu17",
                       "-D_GNU_SOURCE", "-o", os.devnull, "-include",
                       str(FAULTS / "include/sim_extra.h")]
            command += [f"-I{path}" for path in INCLUDES]
            command += [f"-D{name}={value}" for name, value in app.cdefines]
            return subprocess.run([*command, str(source)], capture_output=True, text=True).stderr

        with loopback_build():
            sources = [
                (app, source)
                for name, app in APPS.items()
                for source in [*app_sources(name),
                               *(sorted((ROOT / "scenes").glob("*.c")) if name == "dfc" else [])]
            ]
        with ThreadPoolExecutor(WORKERS) as pool:
            said = [line for output in pool.map(analyze, sources) for line in output.splitlines()
                    if "warning:" in line or "error:" in line]
        self.assertEqual(sorted(set(said)), [])

    def test_the_simulator_catches_a_pointer_into_an_unloaded_plugin(self):
        environment = dict(os.environ, SIM_SELF_TEST=str(self.build / "dfc_card_desfire.so"),
                           ASAN_OPTIONS="detect_leaks=0:abort_on_error=0")
        process = subprocess.run([self.build / "fault_sim"], env=environment, capture_output=True)
        self.assertNotIn(process.returncode, (0, 2, 3), process.stderr)


if __name__ == "__main__":
    unittest.main()
