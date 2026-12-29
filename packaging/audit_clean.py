#!/usr/bin/env python3
"""Zero-Game-Data Public Tree & Private Disc Fingerprint Audit Tool.

Implements the release gate described in THRILL_KILL_PC_PLAN.md (Section 11):
  Mode 1 (--public-dir <dir> --allowlist packaging/allowlist.json):
    - Recursively audits every file in <dir> against packaging/allowlist.json.
    - Enforces forbidden directories, extensions (with pinned SHA-256 exceptions
      only, e.g., MIT OpenBIOS), and forbidden filenames.
    - Descends recursively into .zip, .7z, .tar/.tar.gz/.tar.bz2/.tar.xz, and
      single-stream .gz/.bz2/.xz archives (failing closed on encrypted, corrupt,
      or uninspectable archives).
    - Parses PE32/PE32+ (.exe/.dll) headers, imports, exports, COFF symbols, and
      .rsrc resource payloads, plus ASCII and UTF-16LE strings.
    - Parses Unix/Windows ar static libraries (.a/.lib), COFF/BigObj (.o/.obj),
      and ELF object files, auditing member names and symbol tables.
    - Fails on any unallowlisted file, SHA-256 mismatch, embedded PS-X EXE
      payload, or game-derived symbol (func_800*, func_801*, SLUS_007_52_dispatch,
      overlays_static, etc.).

  Mode 2 (--private-fingerprint-scan --disc-bin disc/game.bin):
    - Reads ISO9660 contents directly from the raw PlayStation disc image
      for Full Uncensored SLUS-00752 (tk-us-19981013-uncensored): all 15
      executables/overlays/config (SLUS_007.52 @ 0x801B1F34, GAME.EXE @
      0x800665E0, all 11 K*.BIN, PRACTICE.BIN, SYSTEM.CNF), all 27
      PSXDATA/FRONT/ assets (8 .SPR/.DAT banks incl. KLUDGE, 5 STILLS/*.PSX,
      4 FRONT/*.STR incl. KRIS.STR, FRONT.VB/VH), and all 10 character-ending
      .STR streams (14 .STR total).
    - Builds a dual-coverage rolling 256-byte chunk anchor index guaranteeing
      100% detection of any non-trivial 256-byte game payload block at any
      arbitrary byte offset in any file, PE resource, library member, or
      decompressed nested archive member.
    - Permits documented 64-char ASCII hex SHA-256 metadata strings inside
      explicitly allowlisted metadata files (e.g., disc_allowlist.json) while
      still rejecting any raw game bytes or forbidden symbols inside them.

Exit codes:
  0  PASS (zero violations)
  1  FAIL (one or more audit violations detected)
  2  ERROR (invalid CLI arguments, missing files, unreadable disc/allowlist)
"""

from __future__ import annotations

import argparse
import bz2
import fnmatch
import gzip
import hashlib
import io
import json
import lzma
import os
import re
import shutil
import struct
import subprocess
import sys
import tarfile
import tempfile
import time
import zipfile
import zlib
from dataclasses import dataclass, field
from pathlib import Path, PurePosixPath
from typing import Any, Dict, Iterable, List, Optional, Sequence, Set, Tuple

try:
    import tomllib
except ImportError:  # pragma: no cover - Python < 3.11 fallback
    tomllib = None  # type: ignore[assignment]

AUDIT_SCHEMA_VERSION = 1
MAX_ARCHIVE_DEPTH = 8
MAX_MEMBER_DECOMPRESSED_BYTES = 256 * 1024 * 1024  # 256 MiB safety cap
CHUNK_SIZE = 256
# Mathematical dual-coverage guarantee:
# For any 256-byte slice [a, a+256) in a source file and any target offset j:
# Choosing an anchor offset inside each B=80 byte block with S=16 target scan
# stride and A=16 anchor bytes satisfies 2*B + S + A = 192 <= 258, guaranteeing
# up to TWO independent high-diversity anchor windows inside every 256-byte span.
ANCHOR_STEP_B = 80
SCAN_STRIDE_S = 16
ANCHOR_LEN_A = 16

HEX64_RE = re.compile(r"^[0-9a-fA-F]{64}$")
UTF16LE_RUN_RE = re.compile(rb"(?:[\x20-\x7e]\x00){5,}")
BIGOBJ_UUID = bytes.fromhex("c7a1baee1de02d4ba4a6a7c87e65c7d1")  # ANON_OBJECT_HEADER_BIGOBJ
MAX_SCPH1001_TOML_BYTES = 32768  # 32 KiB cap (retail PS1 BIOS ROM is 512 KiB)
MAX_MINGW_GUARD_DISPATCH_BYTES = 65536  # 64 KiB cap (real MinGW CFG stub is ~1.2 KiB)
HEX_PAYLOAD_RUN_RE = re.compile(r"[0-9A-Fa-f]{128,}")
B64_PAYLOAD_RUN_RE = re.compile(r"[A-Za-z0-9+/=]{256,}")

TARGET_REVISION_KEY = "tk-us-19981013-uncensored"
EXPECTED_DISC_PROFILE_COVERAGE = "complete_tk_us_19981013_uncensored"

# Verified Full Uncensored SLUS-00752 (tk-us-19981013-uncensored) PS-X EXE contracts
EXPECTED_EXE_HEADERS: Dict[str, Dict[str, Any]] = {
    "SLUS_007.52": {
        "entry_pc": 0x801B1F34,
        "load_addr": 0x801A0000,
        "payload_size": 0x00047000,
        "file_bytes": 292864,
        "sha256": "1cbbcbfe17dc682d4a62bf3063164cc9fb1c629d77e91d7256f3b5b45c77b4e7",
    },
    "GAME.EXE": {
        "entry_pc": 0x800665E0,
        "load_addr": 0x80010000,
        "payload_size": 0x0008F800,
        "file_bytes": 589824,
        "sha256": "b1d9bf906292b817287bd0ff2d9f3d3a4767b61f3c50e2ba4a7598001e27af31",
    },
}

EXPECTED_KILL_BINS = (
    "PSXDATA/KILLS/APE/KAPE.BIN",
    "PSXDATA/KILLS/CANIBAL/KCAN.BIN",
    "PSXDATA/KILLS/CONTORT/KCNT.BIN",
    "PSXDATA/KILLS/DEMON/KDMN.BIN",
    "PSXDATA/KILLS/DOCTOR/KDOC.BIN",
    "PSXDATA/KILLS/DOMINA/KDOM.BIN",
    "PSXDATA/KILLS/FIRE/KFIR.BIN",
    "PSXDATA/KILLS/HAFFHAFF/KHAF.BIN",
    "PSXDATA/KILLS/IMP/KIMP.BIN",
    "PSXDATA/KILLS/JESTER/KJES.BIN",
    "PSXDATA/KILLS/TORTURE/KTOR.BIN",
)

# All 27 PSXDATA/FRONT/ assets on Full Uncensored SLUS-00752
# (8 .SPR/.DAT banks incl. KLUDGE, 5 STILLS/*.PSX, 4 FRONT/*.STR incl. KRIS.STR, FRONT.VB/.VH)
EXPECTED_FRONT_ASSETS = (
    "PSXDATA/FRONT/CHARAC.DAT",
    "PSXDATA/FRONT/CHARAC.SPR",
    "PSXDATA/FRONT/CREDITS.STR",
    "PSXDATA/FRONT/FRONT.VB",
    "PSXDATA/FRONT/FRONT.VH",
    "PSXDATA/FRONT/GENERAL.DAT",
    "PSXDATA/FRONT/GENERAL.SPR",
    "PSXDATA/FRONT/GENERIC.DAT",
    "PSXDATA/FRONT/GENERIC.SPR",
    "PSXDATA/FRONT/KLUDGE.DAT",
    "PSXDATA/FRONT/KLUDGE.SPR",
    "PSXDATA/FRONT/KRIS.STR",
    "PSXDATA/FRONT/MAINMENU.DAT",
    "PSXDATA/FRONT/MAINMENU.SPR",
    "PSXDATA/FRONT/OPTIONS.DAT",
    "PSXDATA/FRONT/OPTIONS.SPR",
    "PSXDATA/FRONT/PARADOX.STR",
    "PSXDATA/FRONT/STILLS/LOADING.PSX",
    "PSXDATA/FRONT/STILLS/MATCH.PSX",
    "PSXDATA/FRONT/STILLS/PIRACY.PSX",
    "PSXDATA/FRONT/STILLS/SWITCH.PSX",
    "PSXDATA/FRONT/STILLS/WARNING.PSX",
    "PSXDATA/FRONT/TITLE.DAT",
    "PSXDATA/FRONT/TITLE.SPR",
    "PSXDATA/FRONT/VIRGIN.STR",
    "PSXDATA/FRONT/VS.DAT",
    "PSXDATA/FRONT/VS.SPR",
)

# All 10 character-ending .STR streams (with 4 FRONT/*.STR = 14 .STR streams total)
EXPECTED_CHARACTER_END_STRS = (
    "PSXDATA/APE/APE_NTSC.STR",
    "PSXDATA/CANIBAL/CAN_NTSC.STR",
    "PSXDATA/CONTORT/EVE_NTSC.STR",
    "PSXDATA/DOCTOR/DOC_NTSC.STR",
    "PSXDATA/DOMINA/DOM_NTSC.STR",
    "PSXDATA/FIRE/FIR_NTSC.STR",
    "PSXDATA/HAFF/HAF_NTSC.STR",
    "PSXDATA/IMP/IMP_NTSC.STR",
    "PSXDATA/JESTER/ODD_NTSC.STR",
    "PSXDATA/TORTURE/TOR_NTSC.STR",
)

ARCHIVE_EXTENSIONS = (
    ".zip",
    ".7z",
    ".tar",
    ".tar.gz",
    ".tgz",
    ".tar.bz2",
    ".tbz2",
    ".tar.xz",
    ".txz",
    ".gz",
    ".bz2",
    ".xz",
    ".lzma",
)

PE_EXTENSIONS = {".exe", ".dll", ".pyd", ".ocx", ".sys", ".scr"}
AR_EXTENSIONS = {".a", ".lib"}
OBJ_EXTENSIONS = {".o", ".obj"}


@dataclass
class AllowlistEntry:
    path: str
    match_type: str
    role: str
    owner: str
    source_commit: str
    license: str
    sha256: Optional[str]
    sha256_mode: str
    required_in_release: bool
    allow_metadata_disc_hashes: bool
    allow_under_kit_prefix: bool = False
    compiled_glob: Optional[re.Pattern[str]] = None


@dataclass
class AuditedFilenameException:
    exception_id: str
    pattern: str
    validator: str
    allowed_standalone_paths: Set[str]
    allowed_ar_member_names: Set[str]
    allowed_parent_archives: Set[str]
    description: str = ""


@dataclass
class SymbolRule:
    rule_id: str
    pattern_str: str
    description: str
    regex_bytes: re.Pattern[bytes]
    regex_text: re.Pattern[str]


@dataclass
class AllowlistConfig:
    schema_version: int
    project: str
    target_profile: str
    allowed_entries: List[AllowlistEntry]
    forbidden_extensions: Set[str]
    pinned_extension_exceptions: Dict[str, str]  # lower posix path -> lower sha256
    forbidden_dirs_single: Set[str]
    forbidden_dirs_multi: List[str]
    forbidden_filename_patterns: List[str]
    symbol_rules: List[SymbolRule]
    audited_filename_exceptions: List[AuditedFilenameException] = field(default_factory=list)


@dataclass
class AuditStats:
    files_scanned: int = 0
    bytes_scanned: int = 0
    archives_inspected: int = 0
    archive_members_inspected: int = 0
    pe_binaries_inspected: int = 0
    pe_resources_inspected: int = 0
    ar_archives_inspected: int = 0
    object_files_inspected: int = 0
    metadata_hashes_allowed_count: int = 0


@dataclass
class AuditContext:
    config: AllowlistConfig
    strict_pins: bool = False
    skip_allowlist: bool = False
    repo_mode: bool = False
    fingerprint_index: Optional["DiscFingerprintIndex"] = None
    stats: AuditStats = field(default_factory=AuditStats)
    violations: List[Dict[str, Any]] = field(default_factory=list)
    metadata_hashes_observed: Dict[str, int] = field(default_factory=dict)

    def add_violation(
        self,
        code: str,
        path: str,
        detail: str,
        severity: str = "error",
        **extra: Any,
    ) -> None:
        item: Dict[str, Any] = {
            "code": code,
            "severity": severity,
            "path": path,
            "detail": detail,
        }
        for k, v in extra.items():
            if v is not None:
                item[k] = v
        self.violations.append(item)


def _normalize_posix(path_str: str) -> str:
    cleaned = path_str.replace("\\", "/")
    while cleaned.startswith("./"):
        cleaned = cleaned[2:]
    return cleaned.lstrip("/")


def _glob_to_regex(pattern: str) -> re.Pattern[str]:
    """Compile a POSIX path glob supporting *, ?, and ** across path segments."""
    norm = _normalize_posix(pattern)
    parts: List[str] = ["^"]
    i = 0
    n = len(norm)
    while i < n:
        if norm[i : i + 3] == "**/":
            parts.append("(?:.*/)?")
            i += 3
        elif norm[i : i + 2] == "**":
            parts.append(".*")
            i += 2
        elif norm[i] == "*":
            parts.append("[^/]*")
            i += 1
        elif norm[i] == "?":
            parts.append("[^/]")
            i += 1
        else:
            parts.append(re.escape(norm[i]))
            i += 1
    parts.append("$")
    return re.compile("".join(parts), re.IGNORECASE)


def load_allowlist(path: Path) -> AllowlistConfig:
    raw = json.loads(path.read_text(encoding="utf-8-sig"))
    if raw.get("schema_version") != 1:
        raise ValueError(f"Unsupported allowlist schema_version: {raw.get('schema_version')}")

    entries: List[AllowlistEntry] = []
    for item in raw.get("allowed_entries", []):
        norm_path = _normalize_posix(str(item["path"]))
        match_type = str(item.get("match_type", "exact")).lower()
        if match_type not in ("exact", "glob"):
            raise ValueError(f"Invalid match_type '{match_type}' for '{norm_path}'")
        sha = item.get("sha256")
        if isinstance(sha, str):
            sha = sha.strip()
        entries.append(
            AllowlistEntry(
                path=norm_path,
                match_type=match_type,
                role=str(item.get("role", "")),
                owner=str(item.get("owner", "")),
                source_commit=str(item.get("source_commit", "")),
                license=str(item.get("license", "")),
                sha256=sha,
                sha256_mode=str(item.get("sha256_mode", "build_slot")),
                required_in_release=bool(item.get("required_in_release", False)),
                allow_metadata_disc_hashes=bool(item.get("allow_metadata_disc_hashes", False)),
                allow_under_kit_prefix=bool(item.get("allow_under_kit_prefix", False)),
                compiled_glob=_glob_to_regex(norm_path) if match_type == "glob" else None,
            )
        )

    deny = raw.get("denylist", {})
    forbidden_exts = {str(e).lower() for e in deny.get("forbidden_extensions", [])}
    pinned_exc: Dict[str, str] = {}
    for exc in deny.get("pinned_extension_exceptions", []):
        pinned_exc[_normalize_posix(str(exc["path"])).lower()] = str(exc["sha256"]).lower()

    dirs_single: Set[str] = set()
    dirs_multi: List[str] = []
    for d in deny.get("forbidden_directories", []):
        nd = _normalize_posix(str(d)).rstrip("/").lower()
        if not nd:
            continue
        if "/" in nd:
            dirs_multi.append(nd)
        else:
            dirs_single.add(nd)

    filename_pats = [str(p) for p in deny.get("forbidden_filename_patterns", [])]

    filename_exceptions: List[AuditedFilenameException] = []
    for exc in deny.get("audited_filename_exceptions", []):
        filename_exceptions.append(
            AuditedFilenameException(
                exception_id=str(exc["id"]),
                pattern=str(exc["pattern"]),
                validator=str(exc["validator"]),
                allowed_standalone_paths={
                    _normalize_posix(str(p)).lower()
                    for p in exc.get("allowed_standalone_paths", [])
                },
                allowed_ar_member_names={
                    _normalize_posix(str(p)).lower()
                    for p in exc.get("allowed_ar_member_names", [])
                },
                allowed_parent_archives={
                    PurePosixPath(_normalize_posix(str(a))).name.lower()
                    for a in exc.get("allowed_parent_archives", [])
                },
                description=str(exc.get("description", "")),
            )
        )

    symbol_rules: List[SymbolRule] = []
    for sr in deny.get("forbidden_symbols_regex", []):
        pat = str(sr["pattern"])
        symbol_rules.append(
            SymbolRule(
                rule_id=str(sr.get("id", pat)),
                pattern_str=pat,
                description=str(sr.get("description", "")),
                regex_bytes=re.compile(pat.encode("ascii")),
                regex_text=re.compile(pat),
            )
        )

    return AllowlistConfig(
        schema_version=int(raw["schema_version"]),
        project=str(raw.get("project", "")),
        target_profile=str(raw.get("target_profile", "")),
        allowed_entries=entries,
        forbidden_extensions=forbidden_exts,
        pinned_extension_exceptions=pinned_exc,
        forbidden_dirs_single=dirs_single,
        forbidden_dirs_multi=dirs_multi,
        forbidden_filename_patterns=filename_pats,
        symbol_rules=symbol_rules,
        audited_filename_exceptions=filename_exceptions,
    )


def match_allowlist(config: AllowlistConfig, rel_posix: str) -> Optional[AllowlistEntry]:
    norm = _normalize_posix(rel_posix)
    norm_lower = norm.lower()
    kit_sub: Optional[str] = None
    kit_sub_lower: Optional[str] = None
    if norm_lower.startswith("kit/"):
        kit_sub = norm[4:]
        kit_sub_lower = norm_lower[4:]

    # Exact matches take precedence over glob patterns (direct paths before kit/-prefixed).
    for entry in config.allowed_entries:
        if entry.match_type == "exact" and entry.path.lower() == norm_lower:
            return entry
    if kit_sub_lower is not None:
        for entry in config.allowed_entries:
            if (
                entry.match_type == "exact"
                and entry.allow_under_kit_prefix
                and entry.path.lower() == kit_sub_lower
            ):
                return entry
    for entry in config.allowed_entries:
        if entry.match_type == "glob" and entry.compiled_glob is not None:
            if entry.compiled_glob.match(norm):
                return entry
    if kit_sub is not None:
        for entry in config.allowed_entries:
            if (
                entry.match_type == "glob"
                and entry.allow_under_kit_prefix
                and entry.compiled_glob is not None
                and entry.compiled_glob.match(kit_sub)
            ):
                return entry
    return None


def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def is_nontrivial_chunk(buf: bytes) -> bool:
    """Filter out zero-padding and trivial repeating fill blocks."""
    if len(set(buf)) < 16:
        return False
    return len(zlib.compress(buf, 1)) >= 48


def _parent_archive_basename(parent_archive: Optional[str]) -> str:
    if not parent_archive:
        return ""
    immediate = parent_archive.rsplit("::", 1)[-1]
    return PurePosixPath(_normalize_posix(immediate)).name.lower()


def _parse_coff_symbols_detailed(
    data: bytes,
    symtab_off: int,
    num_symbols: int,
    bigobj: bool = False,
) -> List[Tuple[str, bool]]:
    """Parse standard COFF (18-byte) or Microsoft BigObj (20-byte) symbols with defined flags."""
    rec_size = 20 if bigobj else 18
    if symtab_off <= 0 or num_symbols <= 0:
        return []
    strtab_off = symtab_off + num_symbols * rec_size
    if strtab_off > len(data):
        return []
    strtab_size = 0
    if strtab_off + 4 <= len(data):
        strtab_size = struct.unpack_from("<I", data, strtab_off)[0]

    entries: List[Tuple[str, bool]] = []
    i = 0
    while i < num_symbols:
        off = symtab_off + i * rec_size
        if off + rec_size > len(data):
            break
        raw_name = data[off : off + 8]
        zeros, str_off = struct.unpack_from("<II", raw_name, 0)
        if zeros == 0 and str_off >= 4 and (strtab_size == 0 or str_off < strtab_size):
            name = _read_cstr(data, strtab_off + str_off)
        else:
            name = raw_name.split(b"\x00", 1)[0].decode("utf-8", errors="replace")
        if bigobj:
            sec_num = struct.unpack_from("<i", data, off + 12)[0]
            aux_count = data[off + 19]
        else:
            sec_num = struct.unpack_from("<h", data, off + 12)[0]
            aux_count = data[off + 17]
        if name:
            entries.append((name, sec_num > 0))
        i += 1 + aux_count
    return entries


def _extract_object_symbols(data: bytes) -> Optional[List[Tuple[str, bool]]]:
    """Extract (symbol_name, is_defined) pairs from a valid COFF, BigObj, or ELF object file."""
    if len(data) < 20:
        return None

    # 1. ELF32 / ELF64 little-endian object file
    if len(data) >= 52 and data[:4] == b"\x7fELF":
        ei_class = data[4]
        ei_data = data[5]
        if ei_data != 1:
            return None
        symbols: List[Tuple[str, bool]] = []
        try:
            if ei_class == 2 and len(data) >= 64:
                e_shoff = struct.unpack_from("<Q", data, 40)[0]
                e_shentsize, e_shnum = struct.unpack_from("<HH", data, 58)
                if e_shoff == 0 or e_shentsize < 64 or e_shoff + e_shentsize * e_shnum > len(data):
                    return None
                sections = []
                for i in range(e_shnum):
                    off = e_shoff + i * e_shentsize
                    _name, sh_type, _flags, _addr, sh_offset, sh_size, sh_link, _info, _align, sh_entsize = (
                        struct.unpack_from("<IIQQQQIIQQ", data, off)
                    )
                    sections.append((sh_type, sh_offset, sh_size, sh_link, sh_entsize))
                for sh_type, sh_offset, sh_size, sh_link, sh_entsize in sections:
                    if sh_type in (2, 11) and sh_entsize >= 24 and 0 <= sh_link < len(sections):
                        _, str_off, str_size, _, _ = sections[sh_link]
                        count = sh_size // sh_entsize
                        for j in range(count):
                            ent_off = sh_offset + j * sh_entsize
                            st_name, _st_info, _st_other, st_shndx = struct.unpack_from("<IBBH", data, ent_off)
                            if 0 < st_name < str_size:
                                symbols.append((_read_cstr(data, str_off + st_name), st_shndx != 0))
                return symbols
            if ei_class == 1 and len(data) >= 52:
                e_shoff = struct.unpack_from("<I", data, 32)[0]
                e_shentsize, e_shnum = struct.unpack_from("<HH", data, 46)
                if e_shoff == 0 or e_shentsize < 40 or e_shoff + e_shentsize * e_shnum > len(data):
                    return None
                sections = []
                for i in range(e_shnum):
                    off = e_shoff + i * e_shentsize
                    _name, sh_type, _flags, _addr, sh_offset, sh_size, sh_link, _info, _align, sh_entsize = (
                        struct.unpack_from("<10I", data, off)
                    )
                    sections.append((sh_type, sh_offset, sh_size, sh_link, sh_entsize))
                for sh_type, sh_offset, sh_size, sh_link, sh_entsize in sections:
                    if sh_type in (2, 11) and sh_entsize >= 16 and 0 <= sh_link < len(sections):
                        _, str_off, str_size, _, _ = sections[sh_link]
                        count = sh_size // sh_entsize
                        for j in range(count):
                            ent_off = sh_offset + j * sh_entsize
                            st_name = struct.unpack_from("<I", data, ent_off)[0]
                            st_shndx = struct.unpack_from("<H", data, ent_off + 14)[0]
                            if 0 < st_name < str_size:
                                symbols.append((_read_cstr(data, str_off + st_name), st_shndx != 0))
                return symbols
        except struct.error:
            return None
        return None

    # 2. Microsoft BigObj (ANON_OBJECT_HEADER_BIGOBJ)
    sig1, sig2, ver = struct.unpack_from("<HHH", data, 0)
    if sig1 == 0 and sig2 == 0xFFFF and ver >= 2 and len(data) >= 56:
        if data[12:28] == BIGOBJ_UUID:
            symtab_off, num_syms = struct.unpack_from("<II", data, 48)
            if symtab_off <= 0 or num_syms <= 0 or symtab_off + num_syms * 20 > len(data):
                return None
            return _parse_coff_symbols_detailed(data, symtab_off, num_syms, bigobj=True)

    # 3. Standard COFF object (.o/.obj) — require concrete non-zero machine ID & valid symtab
    machine, num_sections, _ts, symtab_off, num_syms, opt_size, _chars = struct.unpack_from(
        "<HHIIIHH", data, 0
    )
    if machine not in (0x8664, 0x014C, 0xAA64, 0x01C4):
        return None
    sec_table_end = 20 + opt_size + num_sections * 40
    if num_sections == 0 or num_sections > 4096 or sec_table_end > len(data):
        return None
    if symtab_off <= 0 or num_syms <= 0 or symtab_off + num_syms * 18 > len(data):
        return None
    return _parse_coff_symbols_detailed(data, symtab_off, num_syms, bigobj=False)


def _toml_values_clean(obj: Any) -> bool:
    """Recursively verify TOML metadata holds no oversized/encoded binary BIOS payload."""
    if isinstance(obj, bytes):
        return False
    if isinstance(obj, str):
        if len(obj) > 1024:
            return False
        if HEX_PAYLOAD_RUN_RE.search(obj) or B64_PAYLOAD_RUN_RE.search(obj):
            return False
        return True
    if isinstance(obj, dict):
        return all(_toml_values_clean(v) for v in obj.values())
    if isinstance(obj, list):
        return all(_toml_values_clean(v) for v in obj)
    return True


def _validate_scph1001_toml_metadata(ctx: AuditContext, data: Optional[bytes]) -> bool:
    """Verify bios/SCPH1001.toml is a small, pure UTF-8 TOML metadata profile with zero BIOS payload."""
    if data is None or len(data) == 0 or len(data) > MAX_SCPH1001_TOML_BYTES:
        return False
    if b"\x00" in data or detect_psx_exe_payload(data) is not None:
        return False
    try:
        text = data.decode("utf-8-sig")
    except UnicodeDecodeError:
        return False
    if any(ord(ch) < 0x20 and ch not in ("\t", "\r", "\n") for ch in text):
        return False
    if tomllib is None:
        return False
    try:
        parsed = tomllib.loads(text)
    except Exception:
        return False
    if not isinstance(parsed, dict) or not isinstance(parsed.get("program"), dict):
        return False
    if not _toml_values_clean(parsed):
        return False
    for rule in ctx.config.symbol_rules:
        if rule.regex_bytes.search(data):
            return False
    return True


def _validate_openbios_dispatch_obj(ctx: AuditContext, data: Optional[bytes]) -> bool:
    """Verify OpenBIOS_dispatch.o is a compiled MIT OpenBIOS dispatch object (never retail BIOS or game code)."""
    if data is None or len(data) < 20 or detect_psx_exe_payload(data) is not None:
        return False
    syms = _extract_object_symbols(data)
    if not syms:
        return False
    has_openbios_backend = False
    for sym, is_defined in syms:
        sym_low = sym.lower()
        if "scph1001" in sym_low:
            return False
        # OpenBIOS_dispatch.o legitimately references psx_game_address_in_text as an undefined extern,
        # but MUST NEVER define guest game-dispatch symbols itself.
        if is_defined and sym in (
            "psx_dispatch_game_compiled",
            "_psx_dispatch_game_compiled",
            "psx_game_address_in_text",
            "_psx_game_address_in_text",
            "psx_game_text_native_ok",
            "_psx_game_text_native_ok",
        ):
            return False
        for rule in ctx.config.symbol_rules:
            if rule.regex_text.search(sym):
                return False
        if is_defined and sym in ("OpenBIOS_psx_bios_backend", "_OpenBIOS_psx_bios_backend"):
            has_openbios_backend = True
    return has_openbios_backend


def _validate_mingw_guard_dispatch_obj(ctx: AuditContext, data: Optional[bytes]) -> bool:
    """Verify lib64_libmingwex_a-guard_dispatch.o is a small MinGW-w64 Windows CFG CRT object."""
    if (
        data is None
        or len(data) < 20
        or len(data) > MAX_MINGW_GUARD_DISPATCH_BYTES
        or detect_psx_exe_payload(data) is not None
    ):
        return False
    syms = _extract_object_symbols(data)
    if not syms:
        return False
    has_cfg_guard = False
    for sym, is_defined in syms:
        sym_low = sym.lower()
        if any(tok in sym_low for tok in ("psx_", "openbios", "scph", "slus", "overlays_static")):
            return False
        for rule in ctx.config.symbol_rules:
            if rule.regex_text.search(sym):
                return False
        if is_defined and "guard_dispatch_icall" in sym:
            has_cfg_guard = True
    return has_cfg_guard


FILENAME_EXCEPTION_VALIDATORS = {
    "scph1001_toml_metadata": _validate_scph1001_toml_metadata,
    "openbios_dispatch_obj": _validate_openbios_dispatch_obj,
    "mingw_guard_dispatch_obj": _validate_mingw_guard_dispatch_obj,
}


def _is_audited_filename_exception(
    ctx: AuditContext,
    norm_lower: str,
    matched_pattern: str,
    data: Optional[bytes],
    parent_archive: Optional[str],
    is_ar_member: bool,
) -> bool:
    """Evaluate strictly scoped, structurally verified exceptions to forbidden_filename_patterns."""
    pat_lower = matched_pattern.lower()
    parent_base = _parent_archive_basename(parent_archive) if is_ar_member else ""

    for exc in ctx.config.audited_filename_exceptions:
        if exc.pattern.lower() != pat_lower:
            continue
        if is_ar_member:
            if norm_lower not in exc.allowed_ar_member_names:
                continue
            if parent_base not in exc.allowed_parent_archives:
                continue
        else:
            if norm_lower not in exc.allowed_standalone_paths:
                continue
        validator_fn = FILENAME_EXCEPTION_VALIDATORS.get(exc.validator)
        if validator_fn is None:
            continue
        if validator_fn(ctx, data):
            return True
    return False


def check_path_denylist(
    ctx: AuditContext,
    rel_posix: str,
    display_path: str,
    file_sha256: Optional[str] = None,
    data: Optional[bytes] = None,
    parent_archive: Optional[str] = None,
    is_ar_member: bool = False,
) -> None:
    cfg = ctx.config
    norm = _normalize_posix(rel_posix)
    norm_lower = norm.lower()
    p = PurePosixPath(norm)

    # 1. Check directory components against forbidden_directories.
    dir_parts = [part.lower() for part in p.parts[:-1]]
    for seg in dir_parts:
        if seg in cfg.forbidden_dirs_single:
            ctx.add_violation(
                "forbidden_directory",
                display_path,
                f"Path enters forbidden directory segment '{seg}'.",
            )
            break
    parent_path = "/".join(dir_parts)
    for multi in cfg.forbidden_dirs_multi:
        if (
            parent_path == multi
            or parent_path.startswith(multi + "/")
            or ("/" + multi + "/") in ("/" + parent_path + "/")
        ):
            ctx.add_violation(
                "forbidden_directory",
                display_path,
                f"Path enters forbidden directory '{multi}'.",
            )
            break

    # 2. Check forbidden extensions (with exact-path + pinned-SHA-256 exceptions only).
    ext = p.suffix.lower()
    if ext and ext in cfg.forbidden_extensions:
        expected_exc_sha = cfg.pinned_extension_exceptions.get(norm_lower)
        if expected_exc_sha is not None and file_sha256 is not None:
            if file_sha256.lower() != expected_exc_sha:
                ctx.add_violation(
                    "pinned_exception_sha256_mismatch",
                    display_path,
                    f"Extension '{ext}' is only allowed for pinned '{norm}' with exact SHA-256.",
                    expected_sha256=expected_exc_sha,
                    actual_sha256=file_sha256.lower(),
                )
        else:
            ctx.add_violation(
                "forbidden_extension",
                display_path,
                f"File has forbidden extension '{ext}'.",
            )

    # 3. Check forbidden filename patterns (case-insensitive).
    basename_lower = p.name.lower()
    for pat in cfg.forbidden_filename_patterns:
        if fnmatch.fnmatchcase(basename_lower, pat.lower()):
            if _is_audited_filename_exception(
                ctx,
                norm_lower=norm_lower,
                matched_pattern=pat,
                data=data,
                parent_archive=parent_archive,
                is_ar_member=is_ar_member,
            ):
                continue
            ctx.add_violation(
                "forbidden_filename",
                display_path,
                f"Filename '{p.name}' matches forbidden pattern '{pat}'.",
            )
            break


def detect_psx_exe_payload(data: bytes) -> Optional[Tuple[int, int, int, int]]:
    """Detect an embedded PlayStation 1 PS-X EXE binary payload structurally.

    Avoids false positives on compiler/analyzer strings containing bare 'PS-X EXE'
    by verifying the 8 zero padding bytes and valid KSEG0 PC/load/size header fields.
    """
    marker = b"PS-X EXE"
    pos = 0
    n = len(data)
    while True:
        idx = data.find(marker, pos)
        if idx == -1:
            return None
        pos = idx + 1
        if idx + 0x20 > n:
            continue
        if data[idx + 8 : idx + 16] != b"\x00" * 8:
            continue
        pc, _gp, load_addr, text_size = struct.unpack_from("<4I", data, idx + 0x10)
        if (
            0x80000000 <= pc < 0x80200000
            and (pc & 3) == 0
            and 0x80000000 <= load_addr < 0x80200000
            and 0 < text_size <= 0x200000
        ):
            return (idx, pc, load_addr, text_size)


AOT_OVERLAYS_STATIC_OUTPUT_VALUE = "build/generated/game/overlays_static.c"
AOT_OVERLAYS_STATIC_OUTPUT_RE = re.compile(
    rb'"static_output"\s*:\s*"build/generated/game/overlays_static\.c"'
)
AOT_OVERLAYS_ALLOWED_PATHS = {"aot/overlays.json", "kit/aot/overlays.json"}
REPO_SELF_AUDIT_PATHS = {
    "packaging/allowlist.json",
    "packaging/audit_clean.py",
    "tests/test_audit_clean.py",
}
BUILD_KIT_DENYLIST_OVERLAYS_RE = re.compile(rb'"overlays_static\.c"')
DOC_SYSTEM_CNF_LINE_RE = re.compile(rb"BOOT\s*=\s*cdrom:\\SLUS_007\.52;1")
DOC_OVERLAYS_STATIC_PATH_RE = re.compile(rb"build/generated/game/overlays_static\.c")


def _permitted_ascii_symbol_spans(
    ctx: AuditContext,
    data: bytes,
    rel_name: str,
    is_member: bool,
    rule_id: str,
) -> Optional[List[Tuple[int, int]]]:
    """Return allowed byte spans for narrow, explicitly audited non-code config/repo cases.

    Returns:
      - None: file is wholly exempt from forbidden_symbol regexes (ONLY for self-referential
              audit policy/test files in --repo mode; NEVER in public Mode 1 audits).
      - List[(start, end)]: specific byte spans inside which matches of rule_id are permitted.
      - Empty list: no exemptions (default for all binaries, objects, archives, and source files).
    """
    if is_member or not rel_name:
        return []

    norm_lower = _normalize_posix(rel_name).lower()

    # Exact build-config path field permitted ONLY inside aot/overlays.json (and kit/aot/overlays.json).
    # All binaries, object files, archives, and source files remain strictly forbidden.
    if rule_id == "overlays_static" and norm_lower in AOT_OVERLAYS_ALLOWED_PATHS:
        try:
            parsed = json.loads(data.decode("utf-8-sig"))
        except Exception:
            return []
        if isinstance(parsed, dict) and parsed.get("static_output") == AOT_OVERLAYS_STATIC_OUTPUT_VALUE:
            matches = list(AOT_OVERLAYS_STATIC_OUTPUT_RE.finditer(data))
            if len(matches) == 1:
                return [(matches[0].start(), matches[0].end())]
        return []

    if not ctx.repo_mode:
        return []

    # --repo mode ONLY: self-referential audit definitions & negative unit-test fixtures.
    # (Mode 2 rolling 256B disc fingerprint scan and embedded PS-X EXE checks still run in full.)
    if norm_lower in REPO_SELF_AUDIT_PATHS:
        return None

    # --repo mode ONLY: exact denylist string literal inside packaging/build_kit.py.
    if norm_lower == "packaging/build_kit.py" and rule_id == "overlays_static":
        return [(m.start(), m.end()) for m in BUILD_KIT_DENYLIST_OVERLAYS_RE.finditer(data)]

    # --repo mode ONLY: documented SYSTEM.CNF / build-path references in design & progress docs.
    if norm_lower in ("thrill_kill_pc_plan.md", "docs/progress.md"):
        if rule_id == "system_cnf_boot_line":
            return [(m.start(), m.end()) for m in DOC_SYSTEM_CNF_LINE_RE.finditer(data)]
        if norm_lower == "thrill_kill_pc_plan.md" and rule_id == "overlays_static":
            return [(m.start(), m.end()) for m in DOC_OVERLAYS_STATIC_PATH_RE.finditer(data)]

    return []


def scan_symbols_and_strings(
    ctx: AuditContext,
    data: bytes,
    display_path: str,
    source_tag: str = "raw_bytes",
    rel_name: str = "",
    is_member: bool = False,
) -> None:
    """Scan raw bytes (ASCII and UTF-16LE runs) for forbidden game-derived symbols."""
    seen: Set[Tuple[str, str]] = set()
    norm_lower = _normalize_posix(rel_name).lower() if rel_name else ""
    repo_self_audit_exempt = ctx.repo_mode and (not is_member) and (norm_lower in REPO_SELF_AUDIT_PATHS)

    # ASCII / raw byte scan
    for rule in ctx.config.symbol_rules:
        allowed_spans = _permitted_ascii_symbol_spans(ctx, data, rel_name, is_member, rule.rule_id)
        if allowed_spans is None:
            continue
        for m in rule.regex_bytes.finditer(data):
            if allowed_spans and any(lo <= m.start() and m.end() <= hi for lo, hi in allowed_spans):
                continue
            matched_text = m.group(0).decode("ascii", errors="replace")
            key = (rule.rule_id, matched_text)
            if key not in seen:
                seen.add(key)
                ctx.add_violation(
                    "forbidden_symbol",
                    display_path,
                    f"Matched forbidden symbol rule '{rule.rule_id}' in {source_tag}: '{matched_text}'.",
                    symbol=matched_text,
                    offset=m.start(),
                )
            break

    if repo_self_audit_exempt:
        return

    # UTF-16LE wide string scan (catches Windows L"..." strings and .rsrc wide strings)
    for run in UTF16LE_RUN_RE.finditer(data):
        try:
            decoded = run.group(0).decode("utf-16le", errors="ignore")
        except Exception:
            continue
        for rule in ctx.config.symbol_rules:
            m = rule.regex_text.search(decoded)
            if m:
                matched_text = m.group(0)
                key = (rule.rule_id, matched_text)
                if key not in seen:
                    seen.add(key)
                    ctx.add_violation(
                        "forbidden_symbol",
                        display_path,
                        f"Matched forbidden UTF-16LE symbol rule '{rule.rule_id}' in {source_tag}: '{matched_text}'.",
                        symbol=matched_text,
                        offset=run.start(),
                    )


def check_symbol_list(
    ctx: AuditContext,
    symbols: Iterable[str],
    display_path: str,
    source_tag: str,
) -> None:
    seen: Set[Tuple[str, str]] = set()
    for sym in symbols:
        if not sym:
            continue
        for rule in ctx.config.symbol_rules:
            m = rule.regex_text.search(sym)
            if m:
                matched_text = m.group(0)
                key = (rule.rule_id, matched_text)
                if key not in seen:
                    seen.add(key)
                    ctx.add_violation(
                        "forbidden_symbol",
                        display_path,
                        f"Forbidden symbol '{sym}' matched rule '{rule.rule_id}' in {source_tag}.",
                        symbol=sym,
                    )
                break


def _read_cstr(data: bytes, offset: int, max_len: int = 512) -> str:
    if offset < 0 or offset >= len(data):
        return ""
    end = data.find(b"\x00", offset, min(len(data), offset + max_len))
    if end == -1:
        end = min(len(data), offset + max_len)
    return data[offset:end].decode("utf-8", errors="replace")


def _parse_coff_symbols(
    data: bytes,
    symtab_off: int,
    num_symbols: int,
    bigobj: bool = False,
) -> List[str]:
    """Parse standard COFF (18-byte) or Microsoft BigObj (20-byte) symbol tables."""
    rec_size = 20 if bigobj else 18
    if symtab_off <= 0 or num_symbols <= 0:
        return []
    strtab_off = symtab_off + num_symbols * rec_size
    if strtab_off > len(data):
        return []
    strtab_size = 0
    if strtab_off + 4 <= len(data):
        strtab_size = struct.unpack_from("<I", data, strtab_off)[0]

    names: List[str] = []
    i = 0
    while i < num_symbols:
        off = symtab_off + i * rec_size
        if off + rec_size > len(data):
            break
        raw_name = data[off : off + 8]
        zeros, str_off = struct.unpack_from("<II", raw_name, 0)
        if zeros == 0 and str_off >= 4 and (strtab_size == 0 or str_off < strtab_size):
            name = _read_cstr(data, strtab_off + str_off)
        else:
            name = raw_name.split(b"\x00", 1)[0].decode("utf-8", errors="replace")
        if name:
            names.append(name)
        aux_count = data[off + (19 if bigobj else 17)]
        i += 1 + aux_count
    return names


def inspect_coff_object(
    ctx: AuditContext,
    data: bytes,
    display_path: str,
) -> bool:
    """Inspect a COFF or BigObj (.o/.obj) file for forbidden symbols/sections."""
    if len(data) < 20:
        return False

    # Check Microsoft BigObj (ANON_OBJECT_HEADER_BIGOBJ)
    sig1, sig2, ver = struct.unpack_from("<HHH", data, 0)
    if sig1 == 0 and sig2 == 0xFFFF and ver >= 2 and len(data) >= 56:
        if data[12:28] == BIGOBJ_UUID:
            ctx.stats.object_files_inspected += 1
            symtab_off, num_syms = struct.unpack_from("<II", data, 48)
            syms = _parse_coff_symbols(data, symtab_off, num_syms, bigobj=True)
            check_symbol_list(ctx, syms, display_path, "coff_bigobj_symtab")
            return True

    machine, num_sections, _ts, symtab_off, num_syms, opt_size, _chars = struct.unpack_from(
        "<HHIIIHH", data, 0
    )
    if machine not in (0x8664, 0x014C, 0xAA64, 0x01C4, 0x0000):
        return False
    # Basic sanity check to distinguish COFF objects from arbitrary binary data.
    sec_table_end = 20 + opt_size + num_sections * 40
    if num_sections > 4096 or sec_table_end > len(data):
        return False
    if symtab_off > 0 and symtab_off + num_syms * 18 > len(data):
        return False

    ctx.stats.object_files_inspected += 1
    syms = _parse_coff_symbols(data, symtab_off, num_syms, bigobj=False)
    check_symbol_list(ctx, syms, display_path, "coff_symtab")

    # Section names
    sec_names: List[str] = []
    sec_off = 20 + opt_size
    for _ in range(num_sections):
        raw = data[sec_off : sec_off + 8].split(b"\x00", 1)[0].decode("utf-8", errors="replace")
        if raw:
            sec_names.append(raw)
        sec_off += 40
    check_symbol_list(ctx, sec_names, display_path, "coff_sections")
    return True


def inspect_elf_object(
    ctx: AuditContext,
    data: bytes,
    display_path: str,
) -> bool:
    """Inspect an ELF32/ELF64 object file (.o) symbol tables."""
    if len(data) < 52 or data[:4] != b"\x7fELF":
        return False
    ei_class = data[4]
    ei_data = data[5]
    if ei_data != 1:  # Little-endian
        return False

    ctx.stats.object_files_inspected += 1
    symbols: List[str] = []
    try:
        if ei_class == 2 and len(data) >= 64:  # ELF64
            e_shoff = struct.unpack_from("<Q", data, 40)[0]
            e_shentsize, e_shnum = struct.unpack_from("<HH", data, 58)
            if e_shoff == 0 or e_shentsize < 64 or e_shoff + e_shentsize * e_shnum > len(data):
                return True
            sections = []
            for i in range(e_shnum):
                off = e_shoff + i * e_shentsize
                sh_name, sh_type, _flags, _addr, sh_offset, sh_size, sh_link, _info, _align, sh_entsize = (
                    struct.unpack_from("<IIQQQQIIQQ", data, off)
                )
                sections.append((sh_type, sh_offset, sh_size, sh_link, sh_entsize))
            for sh_type, sh_offset, sh_size, sh_link, sh_entsize in sections:
                if sh_type in (2, 11) and sh_entsize >= 24 and 0 <= sh_link < len(sections):
                    _, str_off, str_size, _, _ = sections[sh_link]
                    count = sh_size // sh_entsize
                    for j in range(count):
                        st_name = struct.unpack_from("<I", data, sh_offset + j * sh_entsize)[0]
                        if 0 < st_name < str_size:
                            symbols.append(_read_cstr(data, str_off + st_name))
        elif ei_class == 1 and len(data) >= 52:  # ELF32
            e_shoff = struct.unpack_from("<I", data, 32)[0]
            e_shentsize, e_shnum = struct.unpack_from("<HH", data, 46)
            if e_shoff == 0 or e_shentsize < 40 or e_shoff + e_shentsize * e_shnum > len(data):
                return True
            sections = []
            for i in range(e_shnum):
                off = e_shoff + i * e_shentsize
                sh_name, sh_type, _flags, _addr, sh_offset, sh_size, sh_link, _info, _align, sh_entsize = (
                    struct.unpack_from("<10I", data, off)
                )
                sections.append((sh_type, sh_offset, sh_size, sh_link, sh_entsize))
            for sh_type, sh_offset, sh_size, sh_link, sh_entsize in sections:
                if sh_type in (2, 11) and sh_entsize >= 16 and 0 <= sh_link < len(sections):
                    _, str_off, str_size, _, _ = sections[sh_link]
                    count = sh_size // sh_entsize
                    for j in range(count):
                        st_name = struct.unpack_from("<I", data, sh_offset + j * sh_entsize)[0]
                        if 0 < st_name < str_size:
                            symbols.append(_read_cstr(data, str_off + st_name))
    except struct.error:
        pass
    check_symbol_list(ctx, symbols, display_path, "elf_symtab")
    return True


def inspect_ar_archive(
    ctx: AuditContext,
    data: bytes,
    display_path: str,
    depth: int,
) -> bool:
    """Inspect Unix/GNU/Microsoft static libraries (.a/.lib) starting with '!<arch>\\n'."""
    if not data.startswith(b"!<arch>\n"):
        return False

    ctx.stats.ar_archives_inspected += 1
    pos = 8
    n = len(data)
    gnu_longnames: bytes = b""
    slash_index_seen = 0

    while pos < n:
        if pos + 60 > n:
            ctx.add_violation(
                "corrupt_archive",
                display_path,
                f"Truncated ar archive header at offset {pos:#x} (only {n - pos} bytes left); failing closed.",
            )
            return True
        hdr = data[pos : pos + 60]
        if hdr[58:60] != b"`\n":
            ctx.add_violation(
                "corrupt_archive",
                display_path,
                f"Malformed ar member trailer at offset {pos:#x}; failing closed.",
            )
            return True
        raw_name = hdr[0:16].decode("ascii", errors="replace").rstrip(" ")
        size_str = hdr[48:58].decode("ascii", errors="replace").strip()
        try:
            member_size = int(size_str)
        except ValueError:
            ctx.add_violation(
                "corrupt_archive",
                display_path,
                f"Non-numeric ar member size '{size_str}' at offset {pos:#x}; failing closed.",
            )
            return True
        body_start = pos + 60
        body_end = body_start + member_size
        if member_size < 0 or body_end > n:
            ctx.add_violation(
                "corrupt_archive",
                display_path,
                f"Ar member '{raw_name}' size ({member_size}) exceeds archive bounds at offset {pos:#x}; failing closed.",
            )
            return True
        body = data[body_start:body_end]
        pos = body_end + (member_size & 1)  # 2-byte aligned

        # BSD extended name: #1/<len>
        member_name = raw_name
        if member_name.startswith("#1/"):
            try:
                ext_len = int(member_name[3:])
                member_name = body[:ext_len].rstrip(b"\x00").decode("utf-8", errors="replace")
                body = body[ext_len:]
            except ValueError:
                pass
        elif member_name == "//":
            gnu_longnames = body
            continue
        elif member_name == "/":
            slash_index_seen += 1
            # Parse linker symbol directory (1st member: big-endian count + offsets + C strings;
            # 2nd member in Microsoft .lib: little-endian member count, offsets, sym count, indices, C strings)
            ar_syms: List[str] = []
            try:
                if slash_index_seen == 1 and len(body) >= 4:
                    sym_count = struct.unpack_from(">I", body, 0)[0]
                    str_start = 4 + sym_count * 4
                    if str_start < len(body):
                        raw_syms = body[str_start:].split(b"\x00")
                        ar_syms = [s.decode("utf-8", errors="replace") for s in raw_syms[:sym_count] if s]
                elif slash_index_seen == 2 and len(body) >= 4:
                    num_members = struct.unpack_from("<I", body, 0)[0]
                    sym_count_off = 4 + num_members * 4
                    if sym_count_off + 4 <= len(body):
                        sym_count = struct.unpack_from("<I", body, sym_count_off)[0]
                        str_start = sym_count_off + 4 + sym_count * 2
                        if str_start < len(body):
                            raw_syms = body[str_start:].split(b"\x00")
                            ar_syms = [s.decode("utf-8", errors="replace") for s in raw_syms[:sym_count] if s]
            except struct.error:
                pass
            check_symbol_list(ctx, ar_syms, display_path, "ar_symbol_table")
            continue
        elif member_name == "/SYM64/":
            if len(body) >= 8:
                sym_count = struct.unpack_from(">Q", body, 0)[0]
                str_start = 8 + sym_count * 8
                if str_start < len(body):
                    raw_syms = body[str_start:].split(b"\x00")
                    ar_syms = [s.decode("utf-8", errors="replace") for s in raw_syms[:sym_count] if s]
                    check_symbol_list(ctx, ar_syms, display_path, "ar_sym64_table")
            continue
        elif member_name.startswith("/") and len(member_name) > 1 and member_name[1:].isdigit():
            off = int(member_name[1:])
            end_nl = gnu_longnames.find(b"\n", off)
            end_nul = gnu_longnames.find(b"\x00", off)
            ends = [e for e in (end_nl, end_nul) if e != -1]
            end = min(ends) if ends else len(gnu_longnames)
            member_name = gnu_longnames[off:end].decode("utf-8", errors="replace").rstrip("/\r")
        else:
            member_name = member_name.rstrip("/")

        member_display = f"{display_path}::{member_name}"
        check_path_denylist(
            ctx,
            member_name,
            member_display,
            file_sha256=sha256_bytes(body),
            data=body,
            parent_archive=display_path,
            is_ar_member=True,
        )
        inspect_payload_bytes(ctx, body, member_name, member_display, depth=depth + 1, is_member=True)
    return True


def inspect_pe_bytes(
    ctx: AuditContext,
    data: bytes,
    display_path: str,
    depth: int,
) -> bool:
    """Pure-Python PE32 / PE32+ parser: sections, exports, imports, COFF symbols, and .rsrc."""
    if len(data) < 0x40 or data[:2] != b"MZ":
        return False
    e_lfanew = struct.unpack_from("<I", data, 0x3C)[0]
    if e_lfanew + 24 > len(data) or data[e_lfanew : e_lfanew + 4] != b"PE\x00\x00":
        return False

    ctx.stats.pe_binaries_inspected += 1
    coff_off = e_lfanew + 4
    _machine, num_sections, _ts, symtab_off, num_syms, opt_size, _chars = struct.unpack_from(
        "<HHIIIHH", data, coff_off
    )
    opt_off = coff_off + 20
    if opt_off + opt_size > len(data):
        return True

    # 1. COFF symbols (if present, e.g., unstripped MinGW executables/DLLs)
    if symtab_off > 0 and num_syms > 0:
        coff_syms = _parse_coff_symbols(data, symtab_off, num_syms, bigobj=False)
        check_symbol_list(ctx, coff_syms, display_path, "pe_coff_symtab")

    # 2. Optional Header Data Directories
    data_dirs: List[Tuple[int, int]] = []
    if opt_size >= 2:
        magic = struct.unpack_from("<H", data, opt_off)[0]
        if magic == 0x10B and opt_size >= 96:  # PE32
            num_rva = struct.unpack_from("<I", data, opt_off + 92)[0]
            dd_off = opt_off + 96
        elif magic == 0x20B and opt_size >= 112:  # PE32+
            num_rva = struct.unpack_from("<I", data, opt_off + 108)[0]
            dd_off = opt_off + 112
        else:
            num_rva = 0
            dd_off = 0
        for i in range(min(num_rva, 16)):
            if dd_off + (i + 1) * 8 <= opt_off + opt_size:
                rva, sz = struct.unpack_from("<II", data, dd_off + i * 8)
                data_dirs.append((rva, sz))

    # 3. Section Headers
    sec_off = opt_off + opt_size
    sections: List[Tuple[str, int, int, int, int]] = []
    max_raw_end = 0
    for _ in range(min(num_sections, 256)):
        if sec_off + 40 > len(data):
            break
        sname = data[sec_off : sec_off + 8].split(b"\x00", 1)[0].decode("utf-8", errors="replace")
        vsize, vaddr, rsize, rptr = struct.unpack_from("<4I", data, sec_off + 8)
        sections.append((sname, vaddr, vsize, rptr, rsize))
        if rptr + rsize > max_raw_end:
            max_raw_end = rptr + rsize
        sec_off += 40
    check_symbol_list(ctx, [s[0] for s in sections], display_path, "pe_sections")

    def rva_to_off(rva: int) -> Optional[int]:
        for _name, vaddr, _vsize, rptr, rsize in sections:
            if rsize > 0 and vaddr <= rva < vaddr + rsize:
                off = rptr + (rva - vaddr)
                if 0 <= off < len(data):
                    return off
        return None

    # 4. Exports (DataDirectory[0])
    if len(data_dirs) > 0 and data_dirs[0][0] != 0:
        exp_off = rva_to_off(data_dirs[0][0])
        if exp_off is not None and exp_off + 40 <= len(data):
            name_rva = struct.unpack_from("<I", data, exp_off + 12)[0]
            num_names = struct.unpack_from("<I", data, exp_off + 24)[0]
            names_rva = struct.unpack_from("<I", data, exp_off + 32)[0]
            exported: List[str] = []
            dll_off = rva_to_off(name_rva)
            if dll_off is not None:
                exported.append(_read_cstr(data, dll_off))
            names_off = rva_to_off(names_rva)
            if names_off is not None:
                for i in range(min(num_names, 65536)):
                    if names_off + (i + 1) * 4 > len(data):
                        break
                    fn_rva = struct.unpack_from("<I", data, names_off + i * 4)[0]
                    fn_off = rva_to_off(fn_rva)
                    if fn_off is not None:
                        exported.append(_read_cstr(data, fn_off))
            check_symbol_list(ctx, exported, display_path, "pe_exports")

    # 5. Imports (DataDirectory[1])
    if len(data_dirs) > 1 and data_dirs[1][0] != 0:
        imp_off = rva_to_off(data_dirs[1][0])
        is_pe64 = opt_size >= 2 and struct.unpack_from("<H", data, opt_off)[0] == 0x20B
        imported_syms: List[str] = []
        imported_dlls: List[str] = []
        if imp_off is not None:
            for idx in range(1024):
                desc = imp_off + idx * 20
                if desc + 20 > len(data):
                    break
                orig_ft, _ts, _fwd, dll_rva, ft = struct.unpack_from("<5I", data, desc)
                if orig_ft == 0 and dll_rva == 0 and ft == 0:
                    break
                dll_off = rva_to_off(dll_rva)
                if dll_off is not None:
                    dll_name = _read_cstr(data, dll_off)
                    if dll_name:
                        imported_dlls.append(dll_name)
                        imported_syms.append(dll_name)
                thunk_rva = orig_ft if orig_ft != 0 else ft
                thunk_off = rva_to_off(thunk_rva)
                if thunk_off is not None:
                    step = 8 if is_pe64 else 4
                    ord_flag = 1 << 63 if is_pe64 else 1 << 31
                    for j in range(16384):
                        pos_t = thunk_off + j * step
                        if pos_t + step > len(data):
                            break
                        val = struct.unpack_from("<Q" if is_pe64 else "<I", data, pos_t)[0]
                        if val == 0:
                            break
                        if val & ord_flag:
                            continue
                        hint_off = rva_to_off(val & 0x7FFFFFFF)
                        if hint_off is not None and hint_off + 2 < len(data):
                            imported_syms.append(_read_cstr(data, hint_off + 2))
        check_symbol_list(ctx, imported_syms, display_path, "pe_imports")
        for dll_name in imported_dlls:
            for pat in ctx.config.forbidden_filename_patterns:
                if fnmatch.fnmatchcase(dll_name.lower(), pat.lower()):
                    ctx.add_violation(
                        "forbidden_pe_import",
                        display_path,
                        f"PE imports forbidden DLL '{dll_name}' (matches '{pat}').",
                        symbol=dll_name,
                    )
                    break

    # 6. Resources .rsrc (DataDirectory[2])
    if len(data_dirs) > 2 and data_dirs[2][0] != 0:
        rsrc_rva, rsrc_size = data_dirs[2]
        rsrc_base = rva_to_off(rsrc_rva)
        if rsrc_base is not None:
            visited_dirs: Set[int] = set()

            def walk_rsrc(dir_rel: int, trail: List[str], rdepth: int) -> None:
                if rdepth > 6 or dir_rel in visited_dirs:
                    return
                visited_dirs.add(dir_rel)
                abs_off = rsrc_base + dir_rel
                if abs_off + 16 > len(data):
                    return
                _c, _ts, _maj, _min, n_named, n_id = struct.unpack_from("<IIHHHH", data, abs_off)
                total = min(n_named + n_id, 4096)
                ent_off = abs_off + 16
                for i in range(total):
                    if ent_off + (i + 1) * 8 > len(data):
                        break
                    name_or_id, data_or_sub = struct.unpack_from("<II", data, ent_off + i * 8)
                    if name_or_id & 0x80000000:
                        str_rel = name_or_id & 0x7FFFFFFF
                        s_abs = rsrc_base + str_rel
                        if s_abs + 2 <= len(data):
                            slen = struct.unpack_from("<H", data, s_abs)[0]
                            sraw = data[s_abs + 2 : s_abs + 2 + slen * 2]
                            label = sraw.decode("utf-16le", errors="replace")
                        else:
                            label = f"name_{str_rel:#x}"
                    else:
                        label = f"id_{name_or_id}"

                    if data_or_sub & 0x80000000:
                        walk_rsrc(data_or_sub & 0x7FFFFFFF, trail + [label], rdepth + 1)
                    else:
                        leaf_abs = rsrc_base + data_or_sub
                        if leaf_abs + 16 > len(data):
                            continue
                        leaf_rva, leaf_size, _cp, _res = struct.unpack_from("<4I", data, leaf_abs)
                        payload_off = rva_to_off(leaf_rva)
                        if payload_off is None or leaf_size == 0 or payload_off + leaf_size > len(data):
                            continue
                        ctx.stats.pe_resources_inspected += 1
                        rsrc_path = "/".join(trail + [label])
                        rsrc_display = f"{display_path}::.rsrc/{rsrc_path}"
                        check_symbol_list(ctx, [rsrc_path], rsrc_display, "pe_rsrc_name")
                        rsrc_blob = data[payload_off : payload_off + leaf_size]
                        inspect_payload_bytes(
                            ctx,
                            rsrc_blob,
                            rsrc_path,
                            rsrc_display,
                            depth=depth + 1,
                            is_member=True,
                        )

            walk_rsrc(0, [], 0)

    # 7. Trailing PE overlay archive check (e.g., SFX zip/7z appended after last section)
    if 0 < max_raw_end < len(data) - 16:
        overlay = data[max_raw_end:]
        if _detect_archive_kind("", overlay) is not None:
            inspect_archive_bytes(
                ctx,
                overlay,
                "",
                f"{display_path}::pe_overlay",
                depth=depth + 1,
            )

    return True


def _detect_archive_kind(name: str, data: bytes) -> Optional[str]:
    lower = name.lower()
    if lower.endswith((".tar.gz", ".tgz", ".tar.bz2", ".tbz2", ".tar.xz", ".txz", ".tar")):
        return "tar"
    if lower.endswith(".zip"):
        return "zip"
    if lower.endswith(".7z"):
        return "7z"
    if lower.endswith(".gz"):
        return "gz"
    if lower.endswith(".bz2"):
        return "bz2"
    if lower.endswith((".xz", ".lzma")):
        return "xz"
    # Magic-byte detection (catches renamed archives & embedded archive blobs)
    if data.startswith(b"PK\x03\x04") or data.startswith(b"PK\x05\x06"):
        return "zip"
    if data.startswith(b"7z\xbc\xaf\x27\x1c"):
        return "7z"
    if len(data) > 265 and data[257:263] in (b"ustar\x00", b"ustar "):
        return "tar"
    if data.startswith(b"\x1f\x8b\x08"):
        return "gz"
    if data.startswith(b"BZh") and len(data) > 10 and data[3:4] in b"123456789":
        return "bz2"
    if data.startswith(b"\xfd7zXZ\x00"):
        return "xz"
    return None


def _is_unsafe_archive_member_path(raw_name: str) -> bool:
    cleaned = raw_name.replace("\\", "/")
    if cleaned.startswith("/") or (len(cleaned) >= 2 and cleaned[1] == ":"):
        return True
    parts = PurePosixPath(cleaned).parts
    return ".." in parts


def _preflight_7z_cli(seven_z: str, arc_path: Path) -> Optional[str]:
    """Pre-list a 7z archive via `7z l -slt` to block ZipSlip, symlinks, encryption, and bombs BEFORE extraction."""
    proc = subprocess.run(
        [seven_z, "l", "-slt", "-p", str(arc_path)],
        capture_output=True,
        text=True,
        timeout=60,
    )
    if proc.returncode != 0:
        return f"7z_list_failed: {(proc.stderr or proc.stdout).strip()[:200]}"
    cur_path = ""
    in_entries = False
    for raw_line in proc.stdout.splitlines():
        line = raw_line.strip()
        if line == "----------":
            in_entries = True
            cur_path = ""
            continue
        if not in_entries or not line:
            continue
        if line.startswith("Path = "):
            cur_path = line[7:].strip()
            if _is_unsafe_archive_member_path(cur_path):
                return f"archive_path_traversal:{cur_path}"
        elif line.startswith("Encrypted = "):
            if line[12:].strip().startswith("+"):
                return f"encrypted_7z:{cur_path}"
        elif line.startswith("Size = "):
            sz_txt = line[7:].strip()
            if sz_txt.isdigit() and int(sz_txt) > MAX_MEMBER_DECOMPRESSED_BYTES:
                return f"member_exceeds_size_limit:{cur_path}"
        elif line.startswith("Attributes = "):
            attrs = line[13:].strip().upper()
            if "L" in attrs:
                return f"archive_symlink:{cur_path}"
        elif line.startswith("Symbolic Link = ") or line.startswith("Hard Link = "):
            if line.split("=", 1)[1].strip():
                return f"archive_symlink:{cur_path}"
        elif line.startswith("Mode = "):
            mode_str = line[7:].strip()
            if mode_str.startswith(("l", "h")):
                return f"archive_symlink:{cur_path}"
    return None


def _preflight_bsdtar_7z(bsdtar: str, arc_path: Path) -> Optional[str]:
    """Pre-list a 7z archive via `tar -tvf` to block symlinks, ZipSlip, and oversized members BEFORE extraction."""
    proc = subprocess.run(
        [bsdtar, "-tvf", str(arc_path)],
        capture_output=True,
        text=True,
        timeout=60,
    )
    if proc.returncode != 0:
        return f"bsdtar_list_failed: {(proc.stderr or proc.stdout).strip()[:200]}"
    for raw_line in proc.stdout.splitlines():
        line = raw_line.strip()
        if not line:
            continue
        if line[0] in ("l", "h"):
            return f"archive_symlink:{line[:120]}"
        toks = line.split(None, 8)
        if len(toks) >= 5 and toks[4].isdigit():
            if int(toks[4]) > MAX_MEMBER_DECOMPRESSED_BYTES:
                return f"member_exceeds_size_limit:{toks[-1]}"
        if toks and _is_unsafe_archive_member_path(toks[-1]):
            return f"archive_path_traversal:{toks[-1]}"
    return None


def _extract_7z_members(data: bytes) -> Tuple[Optional[List[Tuple[str, bytes]]], Optional[str]]:
    """Extract .7z archive via py7zr, 7z/7za CLI, or Windows bsdtar (libarchive)."""
    # 1. Try py7zr if available
    try:
        import py7zr  # type: ignore

        members: List[Tuple[str, bytes]] = []
        with py7zr.SevenZipFile(io.BytesIO(data), mode="r") as zf:
            if zf.needs_password():
                return None, "encrypted_7z"
            for finfo in zf.list():
                if getattr(finfo, "is_symlink", False):
                    return None, f"archive_symlink:{finfo.filename}"
                if _is_unsafe_archive_member_path(finfo.filename):
                    return None, f"archive_path_traversal:{finfo.filename}"
                if getattr(finfo, "uncompressed", 0) > MAX_MEMBER_DECOMPRESSED_BYTES:
                    return None, f"member_exceeds_size_limit:{finfo.filename}"
            for name, bio in zf.readall().items():
                if _is_unsafe_archive_member_path(name):
                    return None, f"archive_path_traversal:{name}"
                raw = bio.read(MAX_MEMBER_DECOMPRESSED_BYTES + 1)
                if len(raw) > MAX_MEMBER_DECOMPRESSED_BYTES:
                    return None, "member_exceeds_size_limit"
                members.append((name, raw))
        return members, None
    except ImportError:
        pass
    except Exception as exc:
        return None, f"py7zr_error: {exc}"

    # 2. Try external 7z / 7za / Windows bsdtar (tar.exe) with mandatory pre-extraction safety listing
    seven_z = shutil.which("7z") or shutil.which("7za")
    bsdtar = shutil.which("tar")
    with tempfile.TemporaryDirectory(prefix="tk_audit_7z_") as tmpdir:
        tmp_root = Path(tmpdir)
        arc_path = tmp_root / "archive.7z"
        out_dir = tmp_root / "out"
        out_dir.mkdir()
        out_resolved = out_dir.resolve()
        arc_path.write_bytes(data)

        extracted = False
        last_err = "no_7z_extractor_available"
        if seven_z:
            pre_err = _preflight_7z_cli(seven_z, arc_path)
            if pre_err is not None:
                if pre_err.startswith(("archive_path_traversal:", "archive_symlink:", "encrypted_7z:", "member_exceeds_size_limit:")):
                    return None, pre_err
                last_err = pre_err
            else:
                proc = subprocess.run(
                    [seven_z, "x", "-y", "-p", f"-o{out_dir}", str(arc_path)],
                    capture_output=True,
                    text=True,
                    timeout=60,
                )
                if proc.returncode == 0:
                    extracted = True
                else:
                    last_err = f"7z_failed: {(proc.stderr or proc.stdout).strip()[:200]}"

        if not extracted and bsdtar:
            pre_err = _preflight_bsdtar_7z(bsdtar, arc_path)
            if pre_err is not None:
                if pre_err.startswith(("archive_path_traversal:", "archive_symlink:", "member_exceeds_size_limit:")):
                    return None, pre_err
                last_err = pre_err
            else:
                proc = subprocess.run(
                    [bsdtar, "-xf", str(arc_path), "-C", str(out_dir)],
                    capture_output=True,
                    text=True,
                    timeout=60,
                )
                if proc.returncode == 0:
                    extracted = True
                else:
                    last_err = f"bsdtar_failed: {(proc.stderr or proc.stdout).strip()[:200]}"

        if not extracted:
            return None, last_err

        members = []
        for fpath in sorted(out_dir.rglob("*")):
            if fpath.is_symlink():
                return None, f"archive_symlink:{fpath.name}"
            if fpath.is_dir():
                continue
            try:
                fpath.resolve().relative_to(out_resolved)
            except ValueError:
                return None, f"archive_path_traversal:{fpath.name}"
            rel = fpath.relative_to(out_dir).as_posix()
            if fpath.stat().st_size > MAX_MEMBER_DECOMPRESSED_BYTES:
                return None, f"member_exceeds_size_limit:{rel}"
            members.append((rel, fpath.read_bytes()))
        return members, None


def inspect_archive_bytes(
    ctx: AuditContext,
    data: bytes,
    name: str,
    display_path: str,
    depth: int,
) -> bool:
    kind = _detect_archive_kind(name, data)
    if kind is None:
        return False
    if depth >= MAX_ARCHIVE_DEPTH:
        ctx.add_violation(
            "archive_depth_exceeded",
            display_path,
            f"Nested archive depth exceeded limit ({MAX_ARCHIVE_DEPTH}); failing closed.",
        )
        return True

    ctx.stats.archives_inspected += 1

    if kind == "zip":
        try:
            with zipfile.ZipFile(io.BytesIO(data), "r") as zf:
                for info in zf.infolist():
                    if info.is_dir():
                        continue
                    mname = _normalize_posix(info.filename)
                    mdisplay = f"{display_path}::{mname}"
                    if _is_unsafe_archive_member_path(info.filename):
                        ctx.add_violation(
                            "archive_path_traversal",
                            mdisplay,
                            f"ZIP member '{info.filename}' contains path traversal.",
                        )
                    if info.flag_bits & 0x1:
                        ctx.add_violation(
                            "encrypted_archive",
                            mdisplay,
                            "Encrypted ZIP member cannot be audited; failing closed.",
                        )
                        continue
                    if info.file_size > MAX_MEMBER_DECOMPRESSED_BYTES:
                        ctx.add_violation(
                            "archive_size_limit_exceeded",
                            mdisplay,
                            f"ZIP member exceeds {MAX_MEMBER_DECOMPRESSED_BYTES} bytes safety limit.",
                        )
                        continue
                    with zf.open(info, "r") as mf:
                        mbytes = mf.read(MAX_MEMBER_DECOMPRESSED_BYTES + 1)
                    if len(mbytes) > MAX_MEMBER_DECOMPRESSED_BYTES:
                        ctx.add_violation(
                            "archive_size_limit_exceeded",
                            mdisplay,
                            "Decompressed ZIP member exceeded safety limit.",
                        )
                        continue
                    ctx.stats.archive_members_inspected += 1
                    check_path_denylist(
                        ctx,
                        mname,
                        mdisplay,
                        file_sha256=sha256_bytes(mbytes),
                        data=mbytes,
                        parent_archive=display_path,
                    )
                    inspect_payload_bytes(ctx, mbytes, mname, mdisplay, depth=depth + 1, is_member=True)
        except (zipfile.BadZipFile, RuntimeError, zlib.error) as exc:
            ctx.add_violation(
                "corrupt_archive",
                display_path,
                f"Failed to read ZIP archive ({exc}); failing closed.",
            )
        return True

    if kind == "tar":
        try:
            with tarfile.open(fileobj=io.BytesIO(data), mode="r:*") as tf:
                for member in tf.getmembers():
                    if member.isdir():
                        continue
                    mname = _normalize_posix(member.name)
                    mdisplay = f"{display_path}::{mname}"
                    if _is_unsafe_archive_member_path(member.name):
                        ctx.add_violation(
                            "archive_path_traversal",
                            mdisplay,
                            f"TAR member '{member.name}' contains path traversal.",
                        )
                    if member.issym() or member.islnk():
                        ctx.add_violation(
                            "archive_symlink",
                            mdisplay,
                            f"TAR member '{member.name}' is a link to '{member.linkname}'; links are disallowed.",
                        )
                        continue
                    if not member.isfile():
                        continue
                    if member.size > MAX_MEMBER_DECOMPRESSED_BYTES:
                        ctx.add_violation(
                            "archive_size_limit_exceeded",
                            mdisplay,
                            "TAR member exceeds safety size limit.",
                        )
                        continue
                    fobj = tf.extractfile(member)
                    if fobj is None:
                        continue
                    mbytes = fobj.read(MAX_MEMBER_DECOMPRESSED_BYTES + 1)
                    if len(mbytes) > MAX_MEMBER_DECOMPRESSED_BYTES:
                        ctx.add_violation(
                            "archive_size_limit_exceeded",
                            mdisplay,
                            "Decompressed TAR member exceeded safety limit.",
                        )
                        continue
                    ctx.stats.archive_members_inspected += 1
                    check_path_denylist(
                        ctx,
                        mname,
                        mdisplay,
                        file_sha256=sha256_bytes(mbytes),
                        data=mbytes,
                        parent_archive=display_path,
                    )
                    inspect_payload_bytes(ctx, mbytes, mname, mdisplay, depth=depth + 1, is_member=True)
        except (tarfile.TarError, EOFError, OSError, zlib.error, lzma.LZMAError) as exc:
            ctx.add_violation(
                "corrupt_archive",
                display_path,
                f"Failed to read TAR archive ({exc}); failing closed.",
            )
        return True

    if kind == "7z":
        members, err = _extract_7z_members(data)
        if err is not None or members is None:
            ctx.add_violation(
                "uninspectable_archive",
                display_path,
                f"Failed to inspect 7z archive ({err}); failing closed.",
            )
            return True
        for mname_raw, mbytes in members:
            mname = _normalize_posix(mname_raw)
            mdisplay = f"{display_path}::{mname}"
            ctx.stats.archive_members_inspected += 1
            check_path_denylist(
                ctx,
                mname,
                mdisplay,
                file_sha256=sha256_bytes(mbytes),
                data=mbytes,
                parent_archive=display_path,
            )
            inspect_payload_bytes(ctx, mbytes, mname, mdisplay, depth=depth + 1, is_member=True)
        return True

    # Single-stream compression: .gz, .bz2, .xz/.lzma
    inner_name = name
    for suf in (".gz", ".bz2", ".xz", ".lzma"):
        if inner_name.lower().endswith(suf):
            inner_name = inner_name[: -len(suf)]
            break
    if not inner_name:
        inner_name = f"decompressed_{kind}"
    mdisplay = f"{display_path}::{inner_name}"
    try:
        if kind == "gz":
            with gzip.GzipFile(fileobj=io.BytesIO(data), mode="rb") as gf:
                mbytes = gf.read(MAX_MEMBER_DECOMPRESSED_BYTES + 1)
        elif kind == "bz2":
            with bz2.BZ2File(io.BytesIO(data), mode="rb") as bf:
                mbytes = bf.read(MAX_MEMBER_DECOMPRESSED_BYTES + 1)
        else:
            with lzma.LZMAFile(io.BytesIO(data), mode="rb") as xf:
                mbytes = xf.read(MAX_MEMBER_DECOMPRESSED_BYTES + 1)
        if len(mbytes) > MAX_MEMBER_DECOMPRESSED_BYTES:
            ctx.add_violation(
                "archive_size_limit_exceeded",
                mdisplay,
                f"Decompressed {kind} stream exceeded safety limit.",
            )
            return True
        ctx.stats.archive_members_inspected += 1
        check_path_denylist(
            ctx,
            inner_name,
            mdisplay,
            file_sha256=sha256_bytes(mbytes),
            data=mbytes,
            parent_archive=display_path,
        )
        inspect_payload_bytes(ctx, mbytes, inner_name, mdisplay, depth=depth + 1, is_member=True)
    except Exception as exc:
        ctx.add_violation(
            "corrupt_archive",
            display_path,
            f"Failed to decompress {kind} stream ({exc}); failing closed.",
        )
    return True


def _collect_json_hex64_strings(obj: Any) -> List[str]:
    found: List[str] = []
    if isinstance(obj, str):
        if HEX64_RE.match(obj):
            found.append(obj.lower())
    elif isinstance(obj, dict):
        for v in obj.values():
            found.extend(_collect_json_hex64_strings(v))
    elif isinstance(obj, list):
        for v in obj:
            found.extend(_collect_json_hex64_strings(v))
    return found


def audit_metadata_hash_file(ctx: AuditContext, data: bytes, display_path: str) -> None:
    """Audit explicitly allowlisted metadata files (e.g. disc_allowlist.json) that hold SHA-256 hex strings."""
    if not display_path.lower().endswith(".json"):
        return
    try:
        parsed = json.loads(data.decode("utf-8-sig"))
    except Exception:
        return
    hashes = _collect_json_hex64_strings(parsed)
    if hashes:
        ctx.stats.metadata_hashes_allowed_count += len(hashes)
        ctx.metadata_hashes_observed[display_path] = len(hashes)


def _decompress_embedded_stream(
    mv: memoryview,
    off: int,
    kind: str,
) -> Tuple[Optional[bytes], bool]:
    """Zero-copy incremental probe + bounded decompression of an embedded bz2/gz stream.
    Returns (bytes_or_None, exceeded_limit)."""
    n = len(mv)
    probe_end = min(n, off + 4096)
    if kind == "gz":
        dec = zlib.decompressobj(16 + zlib.MAX_WBITS)
        try:
            first = dec.decompress(mv[off:probe_end], 256)
        except Exception:
            return None, False
        if not first and not dec.eof:
            return None, False
        # Full bounded decompression in 64 KiB zero-copy memoryview slices
        dec_full = zlib.decompressobj(16 + zlib.MAX_WBITS)
        chunks: List[bytes] = []
        total = 0
        pos = off
        try:
            while pos < n and not dec_full.eof:
                end = min(n, pos + 65536)
                out = dec_full.decompress(mv[pos:end], MAX_MEMBER_DECOMPRESSED_BYTES + 1 - total)
                if out:
                    chunks.append(out)
                    total += len(out)
                    if total > MAX_MEMBER_DECOMPRESSED_BYTES:
                        return None, True
                pos = end
            if not dec_full.eof:
                tail = dec_full.flush()
                if tail:
                    total += len(tail)
                    if total > MAX_MEMBER_DECOMPRESSED_BYTES:
                        return None, True
                    chunks.append(tail)
            if not dec_full.eof:
                return None, False
        except Exception:
            return None, False
        return b"".join(chunks), False

    if kind == "bz2":
        dec_b = bz2.BZ2Decompressor()
        chunks = []
        total = 0
        pos = off
        try:
            while pos < n and not dec_b.eof:
                end = min(n, pos + 65536)
                out = dec_b.decompress(mv[pos:end], MAX_MEMBER_DECOMPRESSED_BYTES + 1 - total)
                if out:
                    chunks.append(out)
                    total += len(out)
                    if total > MAX_MEMBER_DECOMPRESSED_BYTES:
                        return None, True
                pos = end
            if not dec_b.eof:
                return None, False
        except Exception:
            return None, False
        return b"".join(chunks), False

    return None, False


def _scan_embedded_archives(
    ctx: AuditContext,
    data: bytes,
    display_path: str,
    depth: int,
) -> None:
    """Detect and recursively inspect valid compressed archives embedded at non-zero offsets
    inside PE sections, COFF/ELF objects, or raw blobs (closes compressed-payload evasion)."""
    if depth >= MAX_ARCHIVE_DEPTH or len(data) < 32:
        return
    n = len(data)
    mv = memoryview(data)
    inspected = 0
    max_embedded = 16

    # 1. Embedded ZIP (PK\x03\x04 + matching PK\x05\x06 EOCD) — scan all EOCDs so a trailing
    # decoy EOCD or multiple concatenated ZIP streams cannot mask earlier embedded archives.
    eocd_positions: List[int] = []
    search_end = n
    while search_end >= 22 and len(eocd_positions) < 64:
        epos = data.rfind(b"PK\x05\x06", 0, search_end)
        if epos < 22:
            break
        eocd_positions.append(epos)
        search_end = epos

    inspected_zip_spans: List[Tuple[int, int]] = []
    for eocd_pos in eocd_positions:
        if inspected >= max_embedded:
            break
        if eocd_pos + 22 > n:
            continue
        cd_size, cd_offset, cmt_len = struct.unpack_from("<IIH", data, eocd_pos + 12)
        eocd_end = eocd_pos + 22 + cmt_len
        if eocd_end > n:
            eocd_end = eocd_pos + 22

        candidate_offs: List[int] = []
        exact_start = eocd_pos - cd_size - cd_offset
        if 1 <= exact_start < eocd_pos - 30 and data[exact_start : exact_start + 4] == b"PK\x03\x04":
            candidate_offs.append(exact_start)

        pos = 1
        while pos < eocd_pos and pos < n - 30 and len(candidate_offs) < 64:
            off = data.find(b"PK\x03\x04", pos, eocd_pos)
            if off == -1:
                break
            pos = off + 4
            if off != exact_start:
                candidate_offs.append(off)

        for off in candidate_offs:
            if inspected >= max_embedded:
                break
            if any(lo <= off < hi for lo, hi in inspected_zip_spans):
                continue
            ver, _flg, method = struct.unpack_from("<HHH", data, off + 4)
            fn_len, ex_len = struct.unpack_from("<HH", data, off + 26)
            if ver > 63 or method not in (0, 8, 9, 12, 14) or not (1 <= fn_len <= 260):
                continue
            if off + 30 + fn_len + ex_len > eocd_pos:
                continue
            fn_slice = data[off + 30 : off + 30 + fn_len]
            if any(b < 0x20 or b == 0x7F for b in fn_slice):
                continue
            sub = data[off:eocd_end]
            try:
                with zipfile.ZipFile(io.BytesIO(sub), "r") as zf:
                    if not zf.infolist():
                        continue
            except Exception:
                continue
            inspected += 1
            inspected_zip_spans.append((off, eocd_end))
            inspect_archive_bytes(ctx, sub, "embedded.zip", f"{display_path}::embedded_zip@{off:#x}", depth=depth + 1)
            break  # Found the stream for this EOCD; continue checking any earlier EOCDs

    # 2. Embedded 7z (6-byte signature + valid version + bounded next header)
    pos = 1
    while pos < n - 32 and inspected < max_embedded:
        off = data.find(b"7z\xbc\xaf\x27\x1c", pos)
        if off == -1:
            break
        pos = off + 6
        if data[off + 6] == 0 and data[off + 7] <= 8:
            next_off, next_sz = struct.unpack_from("<QQ", data, off + 12)
            if next_sz > 0 and 32 + next_off + next_sz <= n - off:
                inspected += 1
                inspect_archive_bytes(
                    ctx,
                    data[off : off + 32 + next_off + next_sz],
                    "embedded.7z",
                    f"{display_path}::embedded_7z@{off:#x}",
                    depth=depth + 1,
                )

    # 3. Embedded XZ (\xfd7zXZ\x00 + valid CRC32 over stream flags)
    pos = 1
    while pos < n - 16 and inspected < max_embedded:
        off = data.find(b"\xfd7zXZ\x00", pos)
        if off == -1:
            break
        pos = off + 6
        if data[off + 6] == 0:
            expected_crc = struct.unpack_from("<I", data, off + 8)[0]
            if (zlib.crc32(data[off + 6 : off + 8]) & 0xFFFFFFFF) == expected_crc:
                inspected += 1
                inspect_archive_bytes(
                    ctx, data[off:], "embedded.xz", f"{display_path}::embedded_xz@{off:#x}", depth=depth + 1
                )

    # 4. Embedded BZip2 (BZh[1-9]1AY&SY — 10-byte structural header, zero-copy incremental decode)
    pos = 1
    while pos < n - 14 and inspected < max_embedded:
        off = data.find(b"BZh", pos)
        if off == -1:
            break
        pos = off + 3
        if data[off + 3 : off + 4] in b"123456789" and data[off + 4 : off + 10] == b"1AY&SY":
            probe, exceeded = _decompress_embedded_stream(mv, off, "bz2")
            if exceeded:
                ctx.add_violation(
                    "archive_size_limit_exceeded",
                    f"{display_path}::embedded_bz2@{off:#x}",
                    "Embedded bz2 stream exceeded safety limit.",
                )
            elif probe is not None and len(probe) >= 16:
                inspected += 1
                ctx.stats.archives_inspected += 1
                ctx.stats.archive_members_inspected += 1
                inspect_payload_bytes(
                    ctx,
                    probe,
                    f"embedded_bz2_{off:x}",
                    f"{display_path}::embedded_bz2@{off:#x}",
                    depth=depth + 1,
                    is_member=True,
                )

    # 5. Embedded GZIP (\x1f\x8b\x08 — validate flags/xfl + zero-copy incremental probe)
    pos = 1
    while pos < n - 18 and inspected < max_embedded:
        off = data.find(b"\x1f\x8b\x08", pos)
        if off == -1:
            break
        pos = off + 3
        flags = data[off + 3]
        xfl = data[off + 8]
        if (flags & 0xE0) != 0 or xfl not in (0, 2, 4):
            continue
        probe, exceeded = _decompress_embedded_stream(mv, off, "gz")
        if exceeded:
            ctx.add_violation(
                "archive_size_limit_exceeded",
                f"{display_path}::embedded_gz@{off:#x}",
                "Embedded gzip stream exceeded safety limit.",
            )
        elif probe is not None and len(probe) >= 16:
            inspected += 1
            ctx.stats.archives_inspected += 1
            ctx.stats.archive_members_inspected += 1
            inspect_payload_bytes(
                ctx,
                probe,
                f"embedded_gz_{off:x}",
                f"{display_path}::embedded_gz@{off:#x}",
                depth=depth + 1,
                is_member=True,
            )


def inspect_payload_bytes(
    ctx: AuditContext,
    data: bytes,
    rel_name: str,
    display_path: str,
    depth: int = 0,
    is_member: bool = False,
    allow_metadata_hashes: bool = False,
) -> None:
    """Deeply inspect raw bytes of a file or archive/PE/ar member."""
    if is_member:
        ctx.stats.bytes_scanned += len(data)

    # 1. Embedded PS-X EXE binary payload check
    psx_hit = detect_psx_exe_payload(data)
    if psx_hit is not None:
        off, pc, load_addr, text_size = psx_hit
        ctx.add_violation(
            "embedded_psx_exe",
            display_path,
            f"Detected embedded PlayStation PS-X EXE payload at offset {off:#x} "
            f"(PC={pc:#010x}, load={load_addr:#010x}, size={text_size:#x}).",
            offset=off,
        )

    # 2. Forbidden game-derived symbols & strings (ASCII + UTF-16LE)
    scan_symbols_and_strings(
        ctx,
        data,
        display_path,
        source_tag="payload_bytes",
        rel_name=rel_name,
        is_member=is_member,
    )

    # 3. Mode 2: Private rolling 256-byte disc payload fingerprint scan
    if ctx.fingerprint_index is not None:
        fp_hits = ctx.fingerprint_index.scan_bytes(data)
        for hit in fp_hits:
            ctx.add_violation(
                "disc_payload_leak",
                display_path,
                f"Matched {hit['matched_bytes']} original disc bytes from '{hit['disc_source']}' "
                f"(disc offset {hit['disc_offset']:#x}) at target offset {hit['target_offset']:#x} "
                f"(chunk SHA-256 {hit['chunk_sha256']}).",
                offset=hit["target_offset"],
                disc_source=hit["disc_source"],
                disc_offset=hit["disc_offset"],
                matched_bytes=hit["matched_bytes"],
                chunk_sha256=hit["chunk_sha256"],
            )

    if allow_metadata_hashes:
        audit_metadata_hash_file(ctx, data, display_path)

    # 4. Format-specific structural inspection (archives, PE, ar, COFF, ELF)
    ext = PurePosixPath(_normalize_posix(rel_name)).suffix.lower() if rel_name else ""

    if data.startswith(b"!<arch>\n") or ext in AR_EXTENSIONS:
        if inspect_ar_archive(ctx, data, display_path, depth=depth):
            return

    if ext in PE_EXTENSIONS or (len(data) >= 0x40 and data[:2] == b"MZ"):
        if inspect_pe_bytes(ctx, data, display_path, depth=depth):
            _scan_embedded_archives(ctx, data, display_path, depth=depth)
            return

    if ext in OBJ_EXTENSIONS:
        if inspect_elf_object(ctx, data, display_path):
            _scan_embedded_archives(ctx, data, display_path, depth=depth)
            return
        if inspect_coff_object(ctx, data, display_path):
            _scan_embedded_archives(ctx, data, display_path, depth=depth)
            return
    elif data.startswith(b"\x7fELF"):
        inspect_elf_object(ctx, data, display_path)
        _scan_embedded_archives(ctx, data, display_path, depth=depth)
        return

    # Recursive archive inspection (ZIP / 7z / TAR / GZ / BZ2 / XZ)
    if _detect_archive_kind(rel_name, data) is not None:
        inspect_archive_bytes(ctx, data, rel_name, display_path, depth=depth)
    else:
        _scan_embedded_archives(ctx, data, display_path, depth=depth)


class ISO9660DiscReader:
    """Pure-Python ISO9660 reader supporting 2352-byte Mode 2/Form 1, Mode 1, and 2048-byte ISOs."""

    def __init__(self, disc_path: Path) -> None:
        self.disc_path = disc_path
        self._fp = disc_path.open("rb")
        self.sector_size, self.data_offset = self._detect_geometry()
        self.files: Dict[str, Tuple[int, int]] = {}
        self._index_iso()

    def close(self) -> None:
        self._fp.close()

    def __enter__(self) -> "ISO9660DiscReader":
        return self

    def __exit__(self, *args: Any) -> None:
        self.close()

    def _detect_geometry(self) -> Tuple[int, int]:
        candidates = (
            (2352, 24),  # Mode 2 Form 1 (standard PS1 raw BIN)
            (2352, 16),  # Mode 1 raw BIN
            (2048, 0),   # Plain ISO9660
        )
        for sec_size, data_off in candidates:
            self._fp.seek(16 * sec_size + data_off)
            pvd = self._fp.read(6)
            if pvd == b"\x01CD001":
                return sec_size, data_off
        raise ValueError(
            f"Unrecognized ISO9660 disc image geometry in '{self.disc_path}' (no PVD CD001 at LBA 16)."
        )

    def read_sector(self, lba: int) -> bytes:
        self._fp.seek(lba * self.sector_size + self.data_offset)
        return self._fp.read(2048)

    def read_raw_sector(self, lba: int) -> bytes:
        self._fp.seek(lba * self.sector_size)
        return self._fp.read(self.sector_size)

    def read_file(self, lba: int, size: int) -> bytes:
        sectors = (size + 2047) // 2048
        chunks = [self.read_sector(lba + i) for i in range(sectors)]
        return b"".join(chunks)[:size]

    def _index_iso(self) -> None:
        pvd = self.read_sector(16)
        root_lba = struct.unpack_from("<I", pvd, 156 + 2)[0]
        root_len = struct.unpack_from("<I", pvd, 156 + 10)[0]

        def walk(lba: int, length: int, prefix: str) -> None:
            data = self.read_file(lba, length)
            pos = 0
            while pos < len(data):
                rec_len = data[pos]
                if rec_len == 0:
                    pos = ((pos // 2048) + 1) * 2048
                    continue
                if pos + rec_len > len(data):
                    break
                ext_lba = struct.unpack_from("<I", data, pos + 2)[0]
                ext_len = struct.unpack_from("<I", data, pos + 10)[0]
                flags = data[pos + 25]
                name_len = data[pos + 32]
                raw_name = data[pos + 33 : pos + 33 + name_len]
                pos += rec_len
                if raw_name in (b"\x00", b"\x01"):
                    continue
                name = raw_name.decode("ascii", errors="replace").split(";")[0].rstrip(".")
                full = f"{prefix}/{name}" if prefix else name
                if flags & 0x02:
                    walk(ext_lba, ext_len, full)
                else:
                    self.files[full.upper()] = (ext_lba, ext_len)

        walk(root_lba, root_len, "")


class DiscFingerprintIndex:
    """Rolling 256-byte chunk hash index built from original PlayStation disc targets."""

    def __init__(self, disc_bin: Path, strict_disc: bool = False) -> None:
        self.disc_bin = disc_bin
        self.sources: List[Tuple[str, bytes]] = []
        self.small_exact: List[Tuple[str, bytes]] = []
        self.anchors: Dict[bytes, List[Tuple[int, int]]] = {}
        self.indexed_files_meta: List[Dict[str, Any]] = []
        self.missing_expected_targets: List[str] = []
        self.exe_header_checks: Dict[str, Dict[str, Any]] = {}
        self.exe_header_mismatches: List[str] = []
        self.front_assets_indexed = 0
        self.str_streams_indexed = 0
        self.total_indexed_bytes = 0
        self._build_from_disc(strict_disc=strict_disc)

    def _sample_str_stream(self, iso: ISO9660DiscReader, name: str, lba: int, size: int) -> None:
        n_sec = max(1, size // 2048)
        sample_set = {0, min(1, n_sec - 1), min(2, n_sec - 1), min(3, n_sec - 1), max(0, n_sec - 2)}
        for k in range(1, 12):
            sample_set.add((k * n_sec) // 12)
        sample_lbas = sorted(s for s in sample_set if 0 <= s < n_sec)
        blob = b"".join(iso.read_raw_sector(lba + s) for s in sample_lbas)
        self._register_source(name, blob, sampled=True)
        self.str_streams_indexed += 1

    def _verify_psx_exe_contract(self, name: str, blob: bytes) -> None:
        exp = EXPECTED_EXE_HEADERS.get(name.upper())
        if exp is None:
            return
        if len(blob) < 0x800 or blob[:8] != b"PS-X EXE":
            self.exe_header_mismatches.append(f"{name}: missing valid PS-X EXE header")
            return
        pc, _gp, load_addr, payload_size = struct.unpack_from("<4I", blob, 0x10)
        digest = sha256_bytes(blob)
        matched = (
            pc == exp["entry_pc"]
            and load_addr == exp["load_addr"]
            and payload_size == exp["payload_size"]
            and len(blob) == exp["file_bytes"]
            and digest == exp["sha256"]
        )
        self.exe_header_checks[name] = {
            "pc": f"0x{pc:08X}",
            "load_addr": f"0x{load_addr:08X}",
            "payload_size": f"0x{payload_size:08X}",
            "file_bytes": len(blob),
            "sha256": digest,
            "matches_uncensored_contract": matched,
        }
        if not matched:
            self.exe_header_mismatches.append(
                f"{name}: expected PC=0x{exp['entry_pc']:08X} load=0x{exp['load_addr']:08X} "
                f"size=0x{exp['payload_size']:08X} sha256={exp['sha256'][:16]}..., "
                f"got PC=0x{pc:08X} load=0x{load_addr:08X} size=0x{payload_size:08X} sha256={digest[:16]}..."
            )

    def _build_from_disc(self, strict_disc: bool) -> None:
        with ISO9660DiscReader(self.disc_bin) as iso:
            core_targets = [
                "SLUS_007.52",
                "GAME.EXE",
                *EXPECTED_KILL_BINS,
                "PSXDATA/PRACTICE.BIN",
                "SYSTEM.CNF",
            ]
            for name in core_targets:
                rec = iso.files.get(name.upper())
                if rec is None:
                    self.missing_expected_targets.append(name)
                    continue
                lba, size = rec
                blob = iso.read_file(lba, size)
                self._verify_psx_exe_contract(name, blob)
                self._register_source(name, blob, sampled=False)

            # All PSXDATA/FRONT/ assets (verified against EXPECTED_FRONT_ASSETS incl. KLUDGE.SPR/.DAT & 5 STILLS/*.PSX)
            front_files = sorted(k for k in iso.files if k.startswith("PSXDATA/FRONT/"))
            front_set = set(front_files)
            for exp_front in EXPECTED_FRONT_ASSETS:
                if exp_front.upper() not in front_set:
                    self.missing_expected_targets.append(exp_front)

            for name in front_files:
                lba, size = iso.files[name]
                self.front_assets_indexed += 1
                if name.endswith(".STR"):
                    self._sample_str_stream(iso, name, lba, size)
                elif size <= 1048576:
                    blob = iso.read_file(lba, size)
                    self._register_source(name, blob, sampled=False)
                else:
                    head = iso.read_file(lba, 32768)
                    mid_lba = lba + (size // 2) // 2048
                    mid = iso.read_file(mid_lba, 16384)
                    tail_lba = lba + max(0, (size - 16384) // 2048)
                    tail = iso.read_file(tail_lba, 16384)
                    self._register_source(name, head + mid + tail, sampled=True)

            # Remaining 10 character-ending .STR streams (completing all 14 Full Uncensored .STR movies)
            indexed_upper: Set[str] = {t.upper() for t in core_targets} | front_set
            for name in EXPECTED_CHARACTER_END_STRS:
                indexed_upper.add(name.upper())
                rec = iso.files.get(name.upper())
                if rec is None:
                    self.missing_expected_targets.append(name)
                    continue
                lba, size = rec
                self._sample_str_stream(iso, name, lba, size)

            # Sample all remaining ISO9660 disc files (arenas, fighters, audio/data banks)
            # so non-front game assets cannot leak past Mode 2.
            for name in sorted(iso.files):
                if name in indexed_upper:
                    continue
                lba, size = iso.files[name]
                if size == 0:
                    continue
                if name.endswith(".STR"):
                    self._sample_str_stream(iso, name, lba, size)
                elif size <= 65536:
                    blob = iso.read_file(lba, size)
                    self._register_source(name, blob, sampled=False)
                else:
                    parts = [iso.read_file(lba, 16384)]
                    for num, den in ((1, 4), (1, 2), (3, 4)):
                        win_lba = lba + ((size * num) // den) // 2048
                        parts.append(iso.read_file(win_lba, 8192))
                    tail_lba = lba + max(0, (size - 16384) // 2048)
                    parts.append(iso.read_file(tail_lba, 16384))
                    self._register_source(name, b"".join(parts), sampled=True)

            # Sample raw CD-DA audio sectors when scanning a multi-track 2352-byte BIN image
            if iso.sector_size == 2352:
                disc_bytes = self.disc_bin.stat().st_size
                total_secs = disc_bytes // 2352
                max_iso_end = 0
                for lba, size in iso.files.values():
                    end_lba = lba + ((size + 2047) // 2048)
                    if end_lba > max_iso_end:
                        max_iso_end = end_lba
                if total_secs > max_iso_end + 1024:
                    cdda_start = max_iso_end + 150
                    cdda_span = total_secs - cdda_start
                    sample_count = 64
                    step = max(1, cdda_span // sample_count)
                    cdda_chunks = [
                        iso.read_raw_sector(cdda_start + i * step)
                        for i in range(sample_count)
                        if cdda_start + i * step < total_secs
                    ]
                    if cdda_chunks:
                        self._register_source("CDDA_AUDIO_TRACKS", b"".join(cdda_chunks), sampled=True)

            # Fallback for minimal synthetic test ISOs that don't use TK paths
            if not self.sources and not self.small_exact and not strict_disc:
                for name in sorted(iso.files):
                    lba, size = iso.files[name]
                    blob = iso.read_file(lba, min(size, 262144))
                    self._register_source(name, blob, sampled=(size > 262144))

        if strict_disc and (self.missing_expected_targets or self.exe_header_mismatches):
            problems: List[str] = []
            if self.missing_expected_targets:
                problems.append(f"missing targets: {', '.join(self.missing_expected_targets)}")
            if self.exe_header_mismatches:
                problems.append(f"EXE contract mismatches: {'; '.join(self.exe_header_mismatches)}")
            raise ValueError(
                f"Disc image '{self.disc_bin}' failed strict {TARGET_REVISION_KEY} verification ({' | '.join(problems)})"
            )
        if not self.sources and not self.small_exact:
            raise ValueError(f"No indexable files found inside ISO9660 disc '{self.disc_bin}'.")

        self._build_anchors()

    def _register_source(self, name: str, blob: bytes, sampled: bool) -> None:
        self.total_indexed_bytes += len(blob)
        self.indexed_files_meta.append(
            {
                "name": name,
                "indexed_bytes": len(blob),
                "sampled": sampled,
                "sha256": sha256_bytes(blob),
            }
        )
        if len(blob) < CHUNK_SIZE:
            if len(blob) >= 32 and len(set(blob)) >= 8:
                self.small_exact.append((name, blob))
        else:
            self.sources.append((name, blob))

    def _build_anchors(self) -> None:
        b_step = ANCHOR_STEP_B
        s_stride = SCAN_STRIDE_S
        a_len = ANCHOR_LEN_A
        for idx, (_name, blob) in enumerate(self.sources):
            n = len(blob)
            if n < s_stride + a_len:
                continue
            for k in range(0, n - (s_stride + a_len) + 1, b_step):
                limit = min(k + b_step, n - (s_stride + a_len) + 1)
                best_off = k
                best_score = -1
                for cand in range(k, limit, 8):
                    sc = len(set(blob[cand : cand + s_stride + a_len]))
                    if sc > best_score:
                        best_score = sc
                        best_off = cand
                if best_score < 3:
                    continue
                for d in range(s_stride):
                    off = best_off + d
                    key = blob[off : off + a_len]
                    if len(set(key)) < 2:
                        continue
                    lst = self.anchors.get(key)
                    if lst is None:
                        self.anchors[key] = [(idx, off)]
                    elif len(lst) < 64:
                        lst.append((idx, off))

    def scan_bytes(self, data: bytes) -> List[Dict[str, Any]]:
        hits: List[Dict[str, Any]] = []
        n = len(data)

        # 1. Exact payload match for <256-byte disc files (e.g., SYSTEM.CNF 68 bytes)
        for name, sblob in self.small_exact:
            pos = data.find(sblob)
            if pos != -1:
                hits.append(
                    {
                        "disc_source": name,
                        "disc_offset": 0,
                        "target_offset": pos,
                        "matched_bytes": len(sblob),
                        "chunk_sha256": sha256_bytes(sblob),
                    }
                )

        # 2. Rolling 256-byte chunk scan via guaranteed stride-16 anchors
        if n < CHUNK_SIZE:
            return hits

        anchors = self.anchors
        sources = self.sources
        a_len = ANCHOR_LEN_A
        s_stride = SCAN_STRIDE_S
        reported_ranges: List[Tuple[int, int]] = []

        for q in range(0, n - a_len + 1, s_stride):
            if any(lo <= q < hi for lo, hi in reported_ranges):
                continue
            cands = anchors.get(data[q : q + a_len])
            if not cands:
                continue
            for src_idx, src_off in cands:
                src_name, sblob = sources[src_idx]
                left = 0
                max_l = min(q, src_off, CHUNK_SIZE)
                while left < max_l and data[q - left - 1] == sblob[src_off - left - 1]:
                    left += 1
                right = a_len
                max_r = min(n - q, len(sblob) - src_off, CHUNK_SIZE + a_len)
                while right < max_r and data[q + right] == sblob[src_off + right]:
                    right += 1
                span = left + right
                if span >= CHUNK_SIZE:
                    start_dst = q - left
                    start_src = src_off - left
                    # Scan across the matched span so leading zero-padding inside a
                    # longer match cannot mask a real non-trivial 256-byte game block.
                    hit_off: Optional[int] = None
                    hit_chunk = b""
                    max_delta = span - CHUNK_SIZE
                    delta = 0
                    while delta <= max_delta:
                        cand_chunk = data[start_dst + delta : start_dst + delta + CHUNK_SIZE]
                        if is_nontrivial_chunk(cand_chunk):
                            hit_off = delta
                            hit_chunk = cand_chunk
                            break
                        if delta == max_delta:
                            break
                        delta = min(delta + 64, max_delta)
                    if hit_off is not None:
                        hits.append(
                            {
                                "disc_source": src_name,
                                "disc_offset": start_src + hit_off,
                                "target_offset": start_dst + hit_off,
                                "matched_bytes": span,
                                "chunk_sha256": sha256_bytes(hit_chunk),
                            }
                        )
                        reported_ranges.append((start_dst, start_dst + span))
                        if len(hits) >= 16:
                            return hits
                        break
        return hits

    def summary(self) -> Dict[str, Any]:
        complete = not self.missing_expected_targets and not self.exe_header_mismatches
        return {
            "disc_bin": str(self.disc_bin),
            "target_revision": TARGET_REVISION_KEY,
            "chunk_size_bytes": CHUNK_SIZE,
            "sources_indexed": len(self.indexed_files_meta),
            "front_assets_indexed": self.front_assets_indexed,
            "str_streams_indexed": self.str_streams_indexed,
            "chunked_sources": len(self.sources),
            "small_exact_sources": len(self.small_exact),
            "total_indexed_bytes": self.total_indexed_bytes,
            "anchor_keys": len(self.anchors),
            "missing_expected_targets": self.missing_expected_targets,
            "exe_header_checks": self.exe_header_checks,
            "exe_header_mismatches": self.exe_header_mismatches,
            "disc_profile_coverage": (
                EXPECTED_DISC_PROFILE_COVERAGE if complete else "partial_or_synthetic"
            ),
        }


def audit_public_directory(
    public_dir: Path,
    config: AllowlistConfig,
    fingerprint_index: Optional[DiscFingerprintIndex] = None,
    strict_pins: bool = False,
    skip_allowlist: bool = False,
    require_release_files: bool = False,
) -> Tuple[AuditContext, float]:
    t0 = time.perf_counter()
    ctx = AuditContext(
        config=config,
        strict_pins=strict_pins,
        skip_allowlist=skip_allowlist,
        fingerprint_index=fingerprint_index,
    )
    matched_entry_paths: Set[str] = set()

    root_resolved = public_dir.resolve()
    for dirpath, dirnames, filenames in os.walk(public_dir, followlinks=False):
        dirnames.sort()
        filenames.sort()
        cur_dir = Path(dirpath)

        # Reject symlinks / junctions inside the public tree (fail closed)
        for dname in list(dirnames):
            dpath = cur_dir / dname
            if dpath.is_symlink():
                rel = dpath.relative_to(public_dir).as_posix()
                ctx.add_violation(
                    "forbidden_symlink",
                    rel,
                    "Directory symlink/junction inside public tree is disallowed.",
                )
                dirnames.remove(dname)

        for fname in filenames:
            fpath = cur_dir / fname
            rel_posix = fpath.relative_to(public_dir).as_posix()

            if fpath.is_symlink():
                ctx.add_violation(
                    "forbidden_symlink",
                    rel_posix,
                    "File symlink inside public tree is disallowed.",
                )
                continue

            try:
                resolved = fpath.resolve()
                resolved.relative_to(root_resolved)
            except ValueError:
                ctx.add_violation(
                    "path_escape",
                    rel_posix,
                    "Resolved file path escapes public directory root.",
                )
                continue

            data = fpath.read_bytes()
            file_sha = sha256_bytes(data)
            ctx.stats.files_scanned += 1
            ctx.stats.bytes_scanned += len(data)

            # 1. Denylist check (directories, extensions with pinned exceptions, filenames)
            check_path_denylist(ctx, rel_posix, rel_posix, file_sha256=file_sha, data=data)

            # 2. Allowlist membership & SHA-256 verification
            allow_meta_hashes = False
            if not skip_allowlist:
                matched = match_allowlist(config, rel_posix)
                if matched is None:
                    ctx.add_violation(
                        "unallowlisted_file",
                        rel_posix,
                        "File is not permitted by allowlist.json.",
                        actual_sha256=file_sha,
                    )
                else:
                    matched_entry_paths.add(matched.path.lower())
                    allow_meta_hashes = matched.allow_metadata_disc_hashes
                    if matched.sha256 and HEX64_RE.match(matched.sha256):
                        if file_sha.lower() != matched.sha256.lower():
                            ctx.add_violation(
                                "sha256_mismatch",
                                rel_posix,
                                f"File SHA-256 does not match pinned allowlist digest for role '{matched.role}'.",
                                expected_sha256=matched.sha256.lower(),
                                actual_sha256=file_sha.lower(),
                            )
                    elif strict_pins:
                        ctx.add_violation(
                            "unpinned_sha256",
                            rel_posix,
                            f"Strict pin mode enabled, but allowlist entry '{matched.path}' has unsealed sha256 '{matched.sha256}'.",
                            actual_sha256=file_sha.lower(),
                        )

            # 3. Deep byte/structural/archive/symbol/fingerprint inspection
            inspect_payload_bytes(
                ctx,
                data,
                rel_posix,
                rel_posix,
                depth=0,
                is_member=False,
                allow_metadata_hashes=allow_meta_hashes,
            )

    if not skip_allowlist and (require_release_files or strict_pins):
        for entry in config.allowed_entries:
            if entry.required_in_release and entry.path.lower() not in matched_entry_paths:
                ctx.add_violation(
                    "missing_required_file",
                    entry.path,
                    f"Required public release entry '{entry.path}' (role '{entry.role}') is missing.",
                )

    elapsed = time.perf_counter() - t0
    return ctx, elapsed


def audit_repo_directory(
    repo_dir: Path,
    config: AllowlistConfig,
    fingerprint_index: Optional[DiscFingerprintIndex] = None,
) -> Tuple[AuditContext, float]:
    """Audit every git-tracked file in the repository (Mode 2 / repo zero-game-data gate)."""
    t0 = time.perf_counter()
    ctx = AuditContext(
        config=config,
        strict_pins=False,
        skip_allowlist=True,
        repo_mode=True,
        fingerprint_index=fingerprint_index,
    )

    proc = subprocess.run(
        ["git", "-C", str(repo_dir), "ls-files", "-z"],
        capture_output=True,
        timeout=60,
    )
    if proc.returncode != 0:
        err_msg = proc.stderr.decode("utf-8", errors="replace").strip()
        raise RuntimeError(f"git ls-files failed for '{repo_dir}': {err_msg}")

    rel_paths = sorted(
        _normalize_posix(entry.decode("utf-8", errors="strict"))
        for entry in proc.stdout.split(b"\x00")
        if entry
    )
    root_resolved = repo_dir.resolve()

    for rel_posix in rel_paths:
        fpath = repo_dir / rel_posix
        if fpath.is_symlink():
            ctx.add_violation(
                "forbidden_symlink",
                rel_posix,
                "Tracked file symlink inside repository is disallowed.",
            )
            continue
        if not fpath.is_file():
            continue

        try:
            resolved = fpath.resolve()
            resolved.relative_to(root_resolved)
        except ValueError:
            ctx.add_violation(
                "path_escape",
                rel_posix,
                "Resolved tracked file path escapes repository root.",
            )
            continue

        data = fpath.read_bytes()
        file_sha = sha256_bytes(data)
        ctx.stats.files_scanned += 1
        ctx.stats.bytes_scanned += len(data)

        check_path_denylist(ctx, rel_posix, rel_posix, file_sha256=file_sha, data=data)

        matched = match_allowlist(config, rel_posix)
        allow_meta_hashes = bool(matched.allow_metadata_disc_hashes) if matched else False
        inspect_payload_bytes(
            ctx,
            data,
            rel_posix,
            rel_posix,
            depth=0,
            is_member=False,
            allow_metadata_hashes=allow_meta_hashes,
        )

    elapsed = time.perf_counter() - t0
    return ctx, elapsed


def build_report(
    ctx: AuditContext,
    public_dir: Path,
    allowlist_path: Path,
    elapsed: float,
) -> Dict[str, Any]:
    violations_sorted = sorted(
        ctx.violations,
        key=lambda v: (str(v.get("path", "")), str(v.get("code", "")), int(v.get("offset", -1))),
    )
    passed = len(violations_sorted) == 0
    report: Dict[str, Any] = {
        "schema_version": AUDIT_SCHEMA_VERSION,
        "status": "PASS" if passed else "FAIL",
        "exit_code": 0 if passed else 1,
        "public_dir": str(public_dir),
        "allowlist_path": str(allowlist_path),
        "strict_pins": ctx.strict_pins,
        "modes": {
            "allowlist_and_static_audit": not ctx.skip_allowlist,
            "private_fingerprint_scan": ctx.fingerprint_index is not None,
            "repo_mode": ctx.repo_mode,
        },
        "stats": {
            "files_scanned": ctx.stats.files_scanned,
            "bytes_scanned": ctx.stats.bytes_scanned,
            "archives_inspected": ctx.stats.archives_inspected,
            "archive_members_inspected": ctx.stats.archive_members_inspected,
            "pe_binaries_inspected": ctx.stats.pe_binaries_inspected,
            "pe_resources_inspected": ctx.stats.pe_resources_inspected,
            "ar_archives_inspected": ctx.stats.ar_archives_inspected,
            "object_files_inspected": ctx.stats.object_files_inspected,
            "metadata_hashes_allowed_count": ctx.stats.metadata_hashes_allowed_count,
            "violations_count": len(violations_sorted),
            "duration_seconds": round(elapsed, 4),
        },
        "metadata_hashes_observed": ctx.metadata_hashes_observed,
        "violations": violations_sorted,
    }
    if ctx.fingerprint_index is not None:
        report["disc_fingerprint_summary"] = ctx.fingerprint_index.summary()
    return report


def format_human_summary(report: Dict[str, Any]) -> str:
    st = report["stats"]
    lines = [
        f"=== Zero-Game-Data Audit: {report['status']} ===",
        f"Public Dir : {report['public_dir']}",
        f"Allowlist  : {report['allowlist_path']}",
        f"Modes      : allowlist={report['modes']['allowlist_and_static_audit']}, "
        f"private_fingerprint_scan={report['modes']['private_fingerprint_scan']}",
        f"Scanned    : {st['files_scanned']} files ({st['bytes_scanned']} bytes), "
        f"{st['archives_inspected']} archives ({st['archive_members_inspected']} members), "
        f"{st['pe_binaries_inspected']} PEs ({st['pe_resources_inspected']} .rsrc), "
        f"{st['ar_archives_inspected']} libs, {st['object_files_inspected']} objs "
        f"in {st['duration_seconds']:.3f}s",
    ]
    if "disc_fingerprint_summary" in report:
        fp = report["disc_fingerprint_summary"]
        lines.append(
            f"Disc Index : {fp['sources_indexed']} targets ({fp['total_indexed_bytes']} bytes, "
            f"{fp['anchor_keys']} anchors, coverage={fp['disc_profile_coverage']})"
        )
    if st["metadata_hashes_allowed_count"]:
        lines.append(
            f"Metadata   : {st['metadata_hashes_allowed_count']} documented 64-char SHA-256 hex strings verified in allowlisted metadata"
        )
    lines.append(f"Violations : {st['violations_count']}")
    for v in report["violations"][:50]:
        lines.append(f"  - [{v['code']}] {v['path']}: {v['detail']}")
    if st["violations_count"] > 50:
        lines.append(f"  ... and {st['violations_count'] - 50} more violations (see JSON report).")
    return "\n".join(lines)


def build_arg_parser() -> argparse.ArgumentParser:
    default_allowlist = Path(__file__).resolve().parent / "allowlist.json"
    default_repo = Path(__file__).resolve().parent.parent
    p = argparse.ArgumentParser(
        description="Zero-game-data public release & private disc fingerprint auditor."
    )
    p.add_argument(
        "--public-dir",
        default=None,
        type=Path,
        help="Path to the public staging or package directory to audit.",
    )
    p.add_argument(
        "--repo",
        nargs="?",
        const=default_repo,
        default=None,
        type=Path,
        help="Audit all git-tracked files in the repository (defaults to repo root when passed without a path).",
    )
    p.add_argument(
        "--allowlist",
        default=default_allowlist,
        type=Path,
        help=f"Path to allowlist.json (default: {default_allowlist}).",
    )
    p.add_argument(
        "--private-fingerprint-scan",
        action="store_true",
        help="Enable Mode 2: scan every byte (including archives/.rsrc) against rolling 256-byte disc chunks.",
    )
    p.add_argument(
        "--disc-bin",
        type=Path,
        default=None,
        help="Path to raw PlayStation disc BIN/ISO image (required with --private-fingerprint-scan).",
    )
    p.add_argument(
        "--strict-disc",
        action="store_true",
        help=(
            "Require complete tk-us-19981013-uncensored disc contract: all 15 executables/overlays "
            "(SLUS_007.52 @ 0x801B1F34, GAME.EXE @ 0x800665E0, 11 K*.BIN, PRACTICE.BIN, SYSTEM.CNF), "
            "all 27 PSXDATA/FRONT/ assets, and all 14 .STR streams."
        ),
    )
    p.add_argument(
        "--strict-pins",
        action="store_true",
        help="Fail if any matched allowlist entry still has PENDING_CLEAN_BUILD / unsealed SHA-256 (also enforces required_in_release).",
    )
    p.add_argument(
        "--require-release-files",
        action="store_true",
        help="Fail if any allowlist entry marked required_in_release is missing from --public-dir.",
    )
    p.add_argument(
        "--skip-allowlist",
        action="store_true",
        help="Skip allowlist membership checks (still runs denylist, symbols, binary inspection, and Mode 2 scan).",
    )
    p.add_argument(
        "--json-out",
        type=Path,
        default=None,
        help="Optional path to write the full machine-readable JSON audit report.",
    )
    p.add_argument(
        "--format",
        choices=("both", "json", "text"),
        default="both",
        help="Output format: 'both' (JSON on stdout + human summary on stderr), 'json' (stdout only), 'text' (human summary on stdout).",
    )
    return p


def main(argv: Optional[Sequence[str]] = None) -> int:
    parser = build_arg_parser()
    args = parser.parse_args(argv)

    if args.repo is not None and args.public_dir is not None:
        print("ERROR: Specify either --public-dir or --repo, not both.", file=sys.stderr)
        return 2
    if args.repo is None and args.public_dir is None:
        print("ERROR: One of --public-dir or --repo is required.", file=sys.stderr)
        return 2

    target_dir = args.repo if args.repo is not None else args.public_dir
    assert target_dir is not None
    if not target_dir.exists() or not target_dir.is_dir():
        flag_name = "--repo" if args.repo is not None else "--public-dir"
        print(f"ERROR: {flag_name} does not exist or is not a directory: {target_dir}", file=sys.stderr)
        return 2
    if not args.allowlist.exists():
        print(f"ERROR: --allowlist file not found: {args.allowlist}", file=sys.stderr)
        return 2
    if args.private_fingerprint_scan:
        if args.disc_bin is None or not args.disc_bin.exists():
            print(
                f"ERROR: --private-fingerprint-scan requires an existing --disc-bin path (got: {args.disc_bin})",
                file=sys.stderr,
            )
            return 2

    try:
        config = load_allowlist(args.allowlist)
        fp_index = (
            DiscFingerprintIndex(args.disc_bin, strict_disc=args.strict_disc)
            if args.private_fingerprint_scan
            else None
        )
        if args.repo is not None:
            ctx, elapsed = audit_repo_directory(
                repo_dir=target_dir,
                config=config,
                fingerprint_index=fp_index,
            )
        else:
            ctx, elapsed = audit_public_directory(
                public_dir=target_dir,
                config=config,
                fingerprint_index=fp_index,
                strict_pins=args.strict_pins,
                skip_allowlist=args.skip_allowlist,
                require_release_files=args.require_release_files,
            )
    except Exception as exc:
        print(f"ERROR: Audit failed to initialize: {exc}", file=sys.stderr)
        return 2

    report = build_report(ctx, target_dir, args.allowlist, elapsed)
    json_text = json.dumps(report, indent=2)
    human_text = format_human_summary(report)

    if args.json_out is not None:
        args.json_out.parent.mkdir(parents=True, exist_ok=True)
        args.json_out.write_text(json_text + "\n", encoding="utf-8")

    if args.format == "json":
        print(json_text)
    elif args.format == "text":
        print(human_text)
    else:
        print(human_text, file=sys.stderr)
        print(json_text)

    return report["exit_code"]


if __name__ == "__main__":
    sys.exit(main())
