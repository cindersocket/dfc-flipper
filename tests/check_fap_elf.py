#!/usr/bin/env python3
"""Verify built Flipper .fap/.fal ELF relocations and section budgets.

Stock Flipper firmware's dynamic ELF loader (`elf_file.c`) only supports a
subset of ARM relocations and treats an even target address on
`R_ARM_THM_CALL` / `R_ARM_THM_JUMP24` as an ARM-mode `BLX` switch, which
UsageFaults on Cortex-M4. Multi-section `.fal` plugins (`.text` + `.code2`)
rely on cross-section Thumb relocations always targeting odd `STT_FUNC`
symbols rather than `STT_SECTION` symbols.

This checker validates every `.fap` and `.fal` artifact in pure Python so it
can run in both local and GitHub Actions builds without extra dependencies.
"""

from __future__ import annotations

import argparse
from dataclasses import dataclass
from pathlib import Path
import re
import struct
import sys

ELF_MAGIC = b"\x7fELF"
ELFCLASS32 = 1
ELFDATA2LSB = 1
EM_ARM = 40

SHT_SYMTAB = 2
SHT_RELA = 4
SHT_NOBITS = 8
SHT_REL = 9

SHF_ALLOC = 0x2
SHF_EXECINSTR = 0x4

SHN_UNDEF = 0
STT_SECTION = 3

# Exact relocation types supported by stock Flipper firmware's `elf_file.c`.
SUPPORTED_RELOC_TYPES = {
    2: "R_ARM_ABS32",
    3: "R_ARM_REL32",
    10: "R_ARM_THM_CALL",
    28: "R_ARM_CALL",
    30: "R_ARM_THM_JUMP24",
    38: "R_ARM_TARGET1",
    47: "R_ARM_THM_MOVW_ABS_NC",
    48: "R_ARM_THM_MOVT_ABS",
}
THUMB_BRANCH_RELOCS = {10, 30}

# Section size regression budgets (bytes) for release artifacts.
# Limits leave headroom for future fixes while catching unity-build, `.rodata`,
# or `.code2` split regressions immediately.
MAX_EXEC_SECTION_BUDGETS = {
    "dfc.fap": 11500,
    "dfc_card_desfire_ev1.fal": 32 * 1024,
    "dfc_card_desfire.fal": 40 * 1024,
    "dfc_card_desfire_full.fal": 50 * 1024,
    "dfc_reader_ev1.fal": 18 * 1024,
    "dfc_reader.fal": 21 * 1024,
    "dfc_reader_full.fal": 22 * 1024,
    "dfc_codec_desfire_ev1.fal": 14 * 1024,
    "dfc_codec_desfire.fal": 14 * 1024,
    "dfc_codec_desfire_full.fal": 20 * 1024,
    "dfc_text_import.fal": 16 * 1024,
    "dfc_text_export.fal": 14 * 1024,
    "dfc_text_import_full.fal": 22 * 1024,
    "dfc_text_export_full.fal": 21 * 1024,
}
MAX_RODATA_BUDGETS = {
    "dfc.fap": 3200,
    "dfc_card_desfire_ev1.fal": 3328,
    "dfc_card_desfire.fal": 3328,
    "dfc_card_desfire_full.fal": 3456,
    "dfc_codec_desfire_ev1.fal": 800,
    "dfc_codec_desfire.fal": 800,
    "dfc_codec_desfire_full.fal": 850,
    "dfc_reader_ev1.fal": 960,
    "dfc_reader.fal": 960,
    "dfc_reader_full.fal": 960,
}
REQUIRE_CODE2 = {
    "dfc_card_desfire_ev1.fal",
    "dfc_card_desfire.fal",
    "dfc_card_desfire_full.fal",
}
MAX_FAST_REL_BUDGETS = {
    "dfc.fap": 4200,
    "dfc_card_desfire_ev1.fal": 5200,
    "dfc_card_desfire.fal": 5800,
    "dfc_card_desfire_full.fal": 7900,
    "dfc_codec_desfire_ev1.fal": 800,
    "dfc_codec_desfire.fal": 800,
    "dfc_codec_desfire_full.fal": 1000,
    "dfc_reader_ev1.fal": 1050,
    "dfc_reader.fal": 1150,
    "dfc_reader_full.fal": 1150,
    "dfc_text_export.fal": 1000,
    "dfc_text_export_full.fal": 1300,
    "dfc_text_import.fal": 1450,
    "dfc_text_import_full.fal": 1850,
}
MAX_FILE_SIZE_BUDGETS = {
    "dfc.fap": 565 * 1024,
}
MAX_APP_STACK_SIZE = 4 * 1024
# Unity builds resolve all internal calls within .text at assembly time, leaving
# at most 1 intra-.text Thumb branch (from the tiny entry-point stub to *_impl).
MAX_INTRA_TEXT_BRANCH_RELOCS = 1


@dataclass(frozen=True)
class Section:
    index: int
    name: str
    sh_type: int
    sh_flags: int
    sh_offset: int
    sh_size: int
    sh_link: int
    sh_info: int
    sh_entsize: int


@dataclass(frozen=True)
class Symbol:
    name: str
    st_value: int
    st_size: int
    st_info: int
    st_shndx: int

    @property
    def st_type(self) -> int:
        return self.st_info & 0x0F


@dataclass(frozen=True)
class ElfSummary:
    name: str
    text_size: int
    code2_size: int
    rodata_size: int
    data_size: int
    bss_size: int
    fast_rel_size: int
    max_exec_section: int
    reloc_count: int


def _cstr(table: bytes, offset: int) -> str:
    if offset >= len(table):
        return ""
    end = table.find(b"\x00", offset)
    if end == -1:
        end = len(table)
    return table[offset:end].decode("utf-8", errors="replace")


def _parse_sections(raw: bytes) -> list[Section]:
    if len(raw) < 52 or raw[:4] != ELF_MAGIC:
        raise ValueError("not an ELF binary")
    if raw[4] != ELFCLASS32 or raw[5] != ELFDATA2LSB:
        raise ValueError("expected 32-bit little-endian ELF")
    _e_type, e_machine = struct.unpack_from("<HH", raw, 16)
    if e_machine != EM_ARM:
        raise ValueError(f"expected EM_ARM ({EM_ARM}), got {e_machine}")
    e_shoff = struct.unpack_from("<I", raw, 32)[0]
    e_shentsize, e_shnum, e_shstrndx = struct.unpack_from("<HHH", raw, 46)
    if e_shoff == 0 or e_shnum == 0 or e_shentsize < 40:
        raise ValueError("missing section header table")
    if e_shstrndx >= e_shnum:
        raise ValueError("invalid section name string table index")

    raw_shdrs = []
    for i in range(e_shnum):
        off = e_shoff + i * e_shentsize
        if off + 40 > len(raw):
            raise ValueError(f"truncated section header {i}")
        raw_shdrs.append(struct.unpack_from("<IIIIIIIIII", raw, off))

    shstr_off = raw_shdrs[e_shstrndx][4]
    shstr_size = raw_shdrs[e_shstrndx][5]
    shstr = raw[shstr_off : shstr_off + shstr_size]

    sections = []
    for i, sh in enumerate(raw_shdrs):
        name = _cstr(shstr, sh[0])
        sections.append(
            Section(
                index=i,
                name=name,
                sh_type=sh[1],
                sh_flags=sh[2],
                sh_offset=sh[4],
                sh_size=sh[5],
                sh_link=sh[6],
                sh_info=sh[7],
                sh_entsize=sh[9],
            )
        )
    return sections


def _parse_symbols(raw: bytes, sections: list[Section], symtab: Section) -> list[Symbol]:
    if symtab.sh_link >= len(sections):
        raise ValueError("invalid symtab string table link")
    strtab_sec = sections[symtab.sh_link]
    strtab = raw[strtab_sec.sh_offset : strtab_sec.sh_offset + strtab_sec.sh_size]
    entsize = symtab.sh_entsize or 16
    if entsize < 16:
        raise ValueError(f"invalid symbol entry size {entsize}")
    count = symtab.sh_size // entsize
    symbols = []
    for i in range(count):
        off = symtab.sh_offset + i * entsize
        st_name, st_value, st_size, st_info, _st_other, st_shndx = struct.unpack_from(
            "<IIIBBH", raw, off
        )
        symbols.append(
            Symbol(
                name=_cstr(strtab, st_name),
                st_value=st_value,
                st_size=st_size,
                st_info=st_info,
                st_shndx=st_shndx,
            )
        )
    return symbols


def _verify_fast_rel(
    raw: bytes, sec: Section, target: Section, section_count: int, errors: list[str]
) -> None:
    data = raw[sec.sh_offset : sec.sh_offset + sec.sh_size]
    if len(data) < 5:
        errors.append(f"{sec.name}: truncated fast-rel header")
        return
    version, unique_count = struct.unpack_from("<BI", data, 0)
    if version != 1:
        errors.append(f"{sec.name}: unsupported fast-rel version {version}")
        return
    pos = 5
    for idx in range(unique_count):
        if pos >= len(data):
            errors.append(f"{sec.name}: truncated at entry {idx}")
            return
        tag = data[pos]
        pos += 1
        is_local = bool(tag & 0x80)
        rel_type = tag & 0x7F
        if rel_type not in SUPPORTED_RELOC_TYPES:
            errors.append(f"{sec.name}: unsupported fast-rel type {rel_type}")
        if is_local:
            if pos + 8 > len(data):
                errors.append(f"{sec.name}: truncated local entry {idx}")
                return
            sec_idx, sec_val = struct.unpack_from("<II", data, pos)
            pos += 8
            if sec_idx == 0 or sec_idx >= section_count:
                errors.append(f"{sec.name}: local entry {idx} has out-of-range section {sec_idx}")
            if rel_type in THUMB_BRANCH_RELOCS and (sec_val & 1) == 0:
                errors.append(
                    f"{sec.name}: local {SUPPORTED_RELOC_TYPES[rel_type]} targets even "
                    f"st_value=0x{sec_val:x} in section {sec_idx} (would emit ARM BLX)"
                )
        else:
            if pos + 4 > len(data):
                errors.append(f"{sec.name}: truncated external entry {idx}")
                return
            pos += 4
        if pos + 4 > len(data):
            errors.append(f"{sec.name}: truncated offset count at entry {idx}")
            return
        offset_count = struct.unpack_from("<I", data, pos)[0]
        pos += 4
        if pos + 3 * offset_count > len(data):
            errors.append(f"{sec.name}: truncated offset list at entry {idx}")
            return
        for _ in range(offset_count):
            r_offset = data[pos] | (data[pos + 1] << 8) | (data[pos + 2] << 16)
            pos += 3
            if rel_type in THUMB_BRANCH_RELOCS and (r_offset & 1) != 0:
                errors.append(
                    f"{sec.name}: unaligned Thumb branch offset 0x{r_offset:x} in {target.name}"
                )
            if r_offset + 4 > target.sh_size:
                errors.append(
                    f"{sec.name}: offset 0x{r_offset:x} exceeds {target.name} size 0x{target.sh_size:x}"
                )
    if pos != len(data):
        errors.append(f"{sec.name}: {len(data) - pos} unexpected trailing bytes")


SEMVER_RE = re.compile(r"^(\d+)\.(\d+)\.(\d+)$")
FAP_VERSION_RE = re.compile(r'fap_version\s*=\s*"([^"]+)"')
DFC_VERSION_RE = re.compile(r'#define\s+DFC_VERSION\s+"([^"]+)"')


def verify_app_version(
    path: Path, raw: bytes, by_name: dict[str, Section], repo_root: Path | None = None
) -> list[str]:
    """Verify dfc.fap .fapmeta and About .rodata match application.fam and dfc_i.h."""
    root = repo_root if repo_root is not None else Path(__file__).resolve().parents[1]
    manifest_path = root / "application.fam"
    header_path = root / "dfc_i.h"
    if not manifest_path.is_file() or not header_path.is_file():
        return []

    errors: list[str] = []
    manifest_match = FAP_VERSION_RE.search(manifest_path.read_text(encoding="utf-8"))
    if not manifest_match:
        return [f"{path.name}: could not parse fap_version from {manifest_path}"]
    expected = manifest_match.group(1)
    semver = SEMVER_RE.match(expected)
    if not semver:
        return [f"{path.name}: fap_version '{expected}' is not SemVer MAJOR.MINOR.PATCH"]
    major, minor, _patch = (int(semver.group(1)), int(semver.group(2)), int(semver.group(3)))

    header_match = DFC_VERSION_RE.search(header_path.read_text(encoding="utf-8"))
    if not header_match:
        errors.append(f"{path.name}: could not parse DFC_VERSION from {header_path}")
    elif header_match.group(1) != expected:
        errors.append(
            f"{path.name}: dfc_i.h DFC_VERSION '{header_match.group(1)}' != "
            f"application.fam fap_version '{expected}'"
        )

    fapmeta = by_name.get(".fapmeta")
    if fapmeta is None or fapmeta.sh_size < 20:
        errors.append(f"{path.name}: missing or truncated .fapmeta section")
    else:
        meta = raw[fapmeta.sh_offset : fapmeta.sh_offset + fapmeta.sh_size]
        if len(meta) < 20:
            errors.append(f"{path.name}: truncated .fapmeta payload ({len(meta)} B)")
        elif meta[:4] != b"HDGR":
            errors.append(f"{path.name}: unexpected .fapmeta magic {meta[:4]!r}")
        else:
            stack_size = struct.unpack_from("<H", meta, 14)[0]
            if stack_size == 0 or stack_size > MAX_APP_STACK_SIZE:
                errors.append(
                    f"{path.name}: .fapmeta stack_size {stack_size} B exceeds budget "
                    f"{MAX_APP_STACK_SIZE} B"
                )
            packed_version = struct.unpack_from("<I", meta, 16)[0]
            got_major = (packed_version >> 16) & 0xFFFF
            got_minor = packed_version & 0xFFFF
            if (got_major, got_minor) != (major & 0xFFFF, minor & 0xFFFF):
                errors.append(
                    f"{path.name}: .fapmeta app_version {got_major}.{got_minor} != "
                    f"application.fam {major}.{minor}"
                )

    rodata = b"".join(
        raw[sec.sh_offset : sec.sh_offset + sec.sh_size]
        for sec in by_name.values()
        if sec.name == ".rodata" or sec.name.startswith(".rodata.")
    )
    about_title = f"DFC {expected}\x00".encode("ascii")
    if about_title not in rodata:
        errors.append(
            f"{path.name}: About title 'DFC {expected}' not found in .rodata"
        )
    return errors


def verify_elf(
    path: Path, check_budgets: bool = True, repo_root: Path | None = None
) -> tuple[ElfSummary, list[str]]:
    """Inspect one Flipper .fap or .fal binary and return `(summary, errors)`."""
    raw = path.read_bytes()
    sections = _parse_sections(raw)
    by_name = {sec.name: sec for sec in sections}
    errors: list[str] = []

    symtabs = {sec.index: _parse_symbols(raw, sections, sec) for sec in sections if sec.sh_type == SHT_SYMTAB}
    reloc_count = 0
    text_sec = by_name.get(".text")
    text_idx = text_sec.index if text_sec is not None else -1
    intra_text_branches = 0

    for sec in sections:
        if sec.name.startswith((".ARM.", ".rel.ARM.", ".fast.rel.ARM.")):
            continue
        if sec.sh_type == SHT_RELA:
            errors.append(f"{sec.name}: SHT_RELA relocations are unsupported by Flipper elf_file.c")
            continue
        if sec.sh_type == SHT_REL:
            if sec.sh_info >= len(sections):
                errors.append(f"{sec.name}: invalid target section index {sec.sh_info}")
                continue
            target = sections[sec.sh_info]
            if not (target.sh_flags & SHF_ALLOC):
                continue
            symbols = symtabs.get(sec.sh_link)
            if symbols is None:
                errors.append(f"{sec.name}: missing symbol table section {sec.sh_link}")
                continue
            entsize = sec.sh_entsize or 8
            count = sec.sh_size // entsize
            for i in range(count):
                r_offset, r_info = struct.unpack_from("<II", raw, sec.sh_offset + i * entsize)
                rel_type = r_info & 0xFF
                sym_idx = r_info >> 8
                reloc_count += 1
                if rel_type not in SUPPORTED_RELOC_TYPES:
                    errors.append(
                        f"{sec.name}[{i}]: unsupported relocation type {rel_type} at 0x{r_offset:x}"
                    )
                    continue
                if r_offset + 4 > target.sh_size:
                    errors.append(
                        f"{sec.name}[{i}]: offset 0x{r_offset:x} out of bounds for {target.name} "
                        f"(size 0x{target.sh_size:x})"
                    )
                if sym_idx >= len(symbols):
                    errors.append(f"{sec.name}[{i}]: symbol index {sym_idx} out of bounds")
                    continue
                sym = symbols[sym_idx]
                if rel_type in THUMB_BRANCH_RELOCS and sym.st_shndx != SHN_UNDEF:
                    if target.index == text_idx and sym.st_shndx == text_idx:
                        intra_text_branches += 1
                    if sym.st_type == STT_SECTION:
                        errors.append(
                            f"{sec.name}[{i}]: {SUPPORTED_RELOC_TYPES[rel_type]} at 0x{r_offset:x} "
                            f"targets STT_SECTION symbol (section {sym.st_shndx}, st_value=0x{sym.st_value:x})"
                        )
                    elif (sym.st_value & 1) == 0:
                        errors.append(
                            f"{sec.name}[{i}]: {SUPPORTED_RELOC_TYPES[rel_type]} at 0x{r_offset:x} "
                            f"targets even symbol '{sym.name}' (st_value=0x{sym.st_value:x})"
                        )
        elif sec.name.startswith(".fast.rel"):
            target_name = sec.name[len(".fast.rel") :]
            target = by_name.get(target_name)
            if target is None:
                errors.append(f"{sec.name}: target section '{target_name}' missing")
            elif target.sh_flags & SHF_ALLOC:
                _verify_fast_rel(raw, sec, target, len(sections), errors)

    text_size = by_name[".text"].sh_size if ".text" in by_name else 0
    code2_size = by_name[".code2"].sh_size if ".code2" in by_name else 0
    rodata_size = sum(
        sec.sh_size for sec in sections if sec.name == ".rodata" or sec.name.startswith(".rodata.")
    )
    data_size = by_name[".data"].sh_size if ".data" in by_name else 0
    bss_size = by_name[".bss"].sh_size if ".bss" in by_name else 0
    fast_rel_size = sum(
        sec.sh_size
        for sec in sections
        if sec.name.startswith(".fast.rel") and not sec.name.startswith(".fast.rel.ARM.")
    )
    exec_sizes = [
        sec.sh_size
        for sec in sections
        if (sec.sh_flags & (SHF_ALLOC | SHF_EXECINSTR)) == (SHF_ALLOC | SHF_EXECINSTR)
    ]
    max_exec = max(exec_sizes, default=0)

    if path.name in REQUIRE_CODE2 and code2_size == 0:
        errors.append(f"{path.name}: expected non-empty .code2 section for split load")
    if path.name in MAX_EXEC_SECTION_BUDGETS and intra_text_branches > MAX_INTRA_TEXT_BRANCH_RELOCS:
        errors.append(
            f"{path.name}: {intra_text_branches} intra-.text Thumb branch relocations "
            f"exceed unity-TU limit {MAX_INTRA_TEXT_BRANCH_RELOCS}"
        )
    if path.name == "dfc.fap":
        errors.extend(verify_app_version(path, raw, by_name, repo_root=repo_root))

    if check_budgets:
        max_exec_limit = MAX_EXEC_SECTION_BUDGETS.get(path.name)
        if max_exec_limit is not None and max_exec > max_exec_limit:
            errors.append(
                f"{path.name}: largest executable section {max_exec} B exceeds budget {max_exec_limit} B"
            )
        rodata_limit = MAX_RODATA_BUDGETS.get(path.name)
        if rodata_limit is not None and rodata_size > rodata_limit:
            errors.append(
                f"{path.name}: .rodata total {rodata_size} B exceeds budget {rodata_limit} B"
            )
        fast_rel_limit = MAX_FAST_REL_BUDGETS.get(path.name)
        if fast_rel_limit is not None and fast_rel_size > fast_rel_limit:
            errors.append(
                f"{path.name}: .fast.rel total {fast_rel_size} B exceeds budget {fast_rel_limit} B"
            )
        file_size_limit = MAX_FILE_SIZE_BUDGETS.get(path.name)
        if file_size_limit is not None and len(raw) > file_size_limit:
            errors.append(
                f"{path.name}: artifact file size {len(raw)} B exceeds budget {file_size_limit} B"
            )

    summary = ElfSummary(
        name=path.name,
        text_size=text_size,
        code2_size=code2_size,
        rodata_size=rodata_size,
        data_size=data_size,
        bss_size=bss_size,
        fast_rel_size=fast_rel_size,
        max_exec_section=max_exec,
        reloc_count=reloc_count,
    )
    return summary, errors


def discover_artifacts(paths: list[Path]) -> list[Path]:
    found: list[Path] = []
    for path in paths:
        if path.is_dir():
            found.extend(sorted(path.rglob("*.fap")))
            found.extend(sorted(path.rglob("*.fal")))
        else:
            found.append(path)
    return sorted(set(found))


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "paths",
        nargs="*",
        type=Path,
        default=[Path("dist")],
        help="Built .fap/.fal files or directories to scan (default: dist)",
    )
    parser.add_argument(
        "--no-budgets",
        action="store_true",
        help="Validate relocations only and skip section size budgets",
    )
    args = parser.parse_args(argv)
    artifacts = discover_artifacts(args.paths)
    if not artifacts:
        print("No .fap or .fal artifacts found to check.", file=sys.stderr)
        return 1

    all_errors: list[str] = []
    print(
        f"{'artifact':30s} {'text':>7s} {'code2':>7s} {'rodata':>7s} "
        f"{'bss':>6s} {'fastrel':>7s} {'maxX':>7s} {'relocs':>6s}"
    )
    for artifact in artifacts:
        summary, errors = verify_elf(artifact, check_budgets=not args.no_budgets)
        print(
            f"{summary.name:30s} {summary.text_size:7d} {summary.code2_size:7d} "
            f"{summary.rodata_size:7d} {summary.bss_size:6d} {summary.fast_rel_size:7d} "
            f"{summary.max_exec_section:7d} {summary.reloc_count:6d}"
        )
        all_errors.extend(f"{artifact}: {err}" for err in errors)

    if all_errors:
        print("\nELF verification failed:", file=sys.stderr)
        for err in all_errors:
            print(f"  - {err}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
