"""Builds parts of the Flipper app for a computer, as application.fam describes them."""

from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import subprocess
import sys
import tempfile
from types import SimpleNamespace


ROOT = Path(__file__).resolve().parents[1]
HOST = ROOT / "tests/host"
STUB = HOST / "flipper_stub.c"


def apps():
    """Every App of the manifest by its id."""
    found = {}

    def app(**fields):
        found[fields["appid"]] = SimpleNamespace(**fields)

    manifest = ROOT / "application.fam"
    kinds = SimpleNamespace(EXTERNAL="external", PLUGIN="plugin")
    names = {
        "App": app,
        "Lib": lambda **fields: SimpleNamespace(**fields),
        "FlipperAppType": kinds,
        "app_manifest_path": str(manifest),
        "DFC_HOST_BUILD": True,
    }
    exec(compile(manifest.read_text(), str(manifest), "exec"), names, {})
    return found


def flipper_defines(appid="dfc_codec_desfire"):
    return [f"-D{name}={value}" for name, value in apps()[appid].cdefines]


def core_sources(appid):
    app = apps()[appid]
    return [
        ROOT / "lib" / library.name / source
        for library in app.fap_private_libs
        for source in library.sources
    ]


def app_sources(appid):
    patterns = apps()[appid].sources
    excluded = {
        path
        for pattern in patterns
        if pattern.startswith("!")
        for path in ROOT.glob(pattern[1:])
    }
    return [
        path
        for pattern in patterns
        if not pattern.startswith("!")
        for path in sorted(ROOT.glob(pattern))
        if path not in excluded
    ]


def codec_of(appid):
    """The codec plugin of the build that the engine or reader `appid` belongs to."""
    return "dfc_codec_desfire" + appid.removeprefix("dfc_card_desfire").removeprefix("dfc_reader")


# An engine is built without the codec, and a reader without the emulator. One
# host test program can hold them together only as one combined build.
ENGINE_ONLY = ("DFC_ENABLE_DER_DECODER", "DFC_ENABLE_DER_ENCODER")
READER_ONLY = ("DFC_ENABLE_EMULATOR",)


def build(appid, sources, executable, plugin=True, codec=False):
    """Compile host `sources` with the plugin `appid`, or with only its libraries.

    With `codec`, the engine `appid` and the codec plugin of its build go into the one
    program. The fault tests load them as the separate libraries they are on the device.
    """
    app = apps()[appid]
    sources = [*sources, STUB, *core_sources(appid)]
    cdefines = app.cdefines
    if plugin:
        sources += app_sources(appid)
    else:
        sources += sorted((ROOT / "port").glob("*.c"))
    if codec:
        sources += [*core_sources(codec_of(appid)), *app_sources(codec_of(appid))]
        drop = ENGINE_ONLY
        if appid.startswith("dfc_reader"):
            sources += core_sources("dfc_card_desfire" + appid.removeprefix("dfc_reader"))
            drop = ENGINE_ONLY + READER_ONLY
        sources = list(dict.fromkeys(sources))
        cdefines = [(name, value) for name, value in cdefines if name not in drop]
    options = ["-std=gnu17", "-O1", "-g", "-Wall", "-Wextra", "-fsanitize=address,undefined"]
    options += ["-fno-sanitize-recover=all", "-Wno-unused-parameter", f"-I{HOST / 'include'}"]
    options += [f"-I{ROOT / 'lib/dfc-core/src'}", f"-I{ROOT / 'lib/dfc-core/port'}"]
    options += [f"-I{ROOT / 'lib/tiny-crypto-c/src'}", f"-I{ROOT}"]
    options += [f"-D{name}={value}" for name, value in cdefines]
    # As in the app, what nothing calls is left out.
    options.append("-ffunction-sections")
    dead = "-Wl,-dead_strip" if sys.platform == "darwin" else "-Wl,--gc-sections"
    compiler = os.environ.get("CC", "cc")
    with tempfile.TemporaryDirectory(prefix="dfc-build-") as temporary:
        objects = [str(Path(temporary) / f"{index}.o") for index in range(len(sources))]

        def compile_one(pair):
            source, output = pair
            subprocess.run([compiler, *options, "-c", str(source), "-o", output], check=True)

        with ThreadPoolExecutor(max_workers=4) as pool:
            list(pool.map(compile_one, zip(sources, objects)))
        subprocess.run([compiler, *options, dead, *objects, "-o", str(executable)], check=True)


def convert(appid, source, output):
    """Run a text plugin on one file."""
    with tempfile.TemporaryDirectory(prefix="dfc-text-") as temporary:
        executable = Path(temporary) / "text_host"
        build(appid, [HOST / "text_host.c"], executable)
        return subprocess.run([str(executable), str(source), str(output)]).returncode
