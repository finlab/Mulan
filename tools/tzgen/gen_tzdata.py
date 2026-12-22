#!/usr/bin/env python3
"""Generate the embedded ``std.datetime.tz.data`` tzdata table (``MTZ1``).

Sources (vendored under ``tools/tzgen/``, verified against SHA-256 manifests):
  - IANA tzdata 2026b (https://data.iana.org/time-zones/releases/tzdata2026b.tar.gz,
    tarball sha256 114543d9f19a6bfeb5bca43686aea173d38755a3db1f2eec112647ae92c6f544):
    main zone files, ``backward`` links, ``zone.tab`` / ``zone1970.tab``,
    ``version`` and ``LICENSE`` in ``tzdata2026b/`` with ``SHA256SUMS``
    (manifest sha256 a213423aa879744fb918a0e181de62ea92f0a8d08b53909bd5456bff9b19f747).
  - CLDR 42 ``windowsZones.xml``
    (https://raw.githubusercontent.com/unicode-org/cldr/release-42/common/supplemental/windowsZones.xml,
    sha256 75fb0a4041124dfe487a39f5e30bd5adb90ed1040b047980db4593722c1d8ee1)
    in ``cldr/windowsZones.xml`` with ``cldr/SHA256SUMS``
    (manifest sha256 a65d2fb34c0e5f3f7fbf74d7dbb7401eb8cc20292d139b03f9d257135a3b21a1).

The source is compiled with the reference ``zic`` (tzcode 2026b, ``-b slim``;
local build reports ``zic (tzcode) 2026b-dirty``); the generator locates it via
``--zic``, the ``ZIC`` environment variable, ``PATH``, then
``C:/msys64/usr/bin/zic.exe``.  Each compiled TZif v2/v3 file is converted to
the format defined in ``spec/lib_spec/timezone-api.md`` §3: header (80 bytes),
zone/alias/type/transition/future-rule/windows tables and a string pool, all
little-endian, with every offset from the start of the file.  The TZif footer
(POSIX TZ string) becomes one future rule per zone; fixed footers use
``has_dst = 0`` + ``std_offset`` and zero schedule fields.  The initial local
type is TZif type 0; ``backzone`` is not used; ``Factory`` is included.

Output: ``libs/std/datetime/tz/tzdata.bin`` (written by default).
Generated table (tzdata 2026b, zic (tzcode) 2026b-dirty):
  226,337 bytes,
  sha256 a6b9c6d0dc7ad67a158f729430c9371721f63d4b387739198853b0366e0ceae7
  341 zones, 257 aliases, 1,588 types, 16,842 transitions, 341 future rules,
  139 Windows keys.

The generator always self-checks: it re-parses the produced bytes with an
independent reader (layout, offsets, ordering, field ranges) and compares
``offset_at`` / ``is_dst_at`` semantics against Python's ``zoneinfo`` (pip
``tzdata`` 2026b) at explicit transitions, probe instants and future-rule
boundaries for every canonical zone.
"""

from __future__ import annotations

import argparse
import calendar
import datetime as _dt
import hashlib
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import xml.etree.ElementTree as ET
from dataclasses import dataclass
from pathlib import Path

TZDATA_VERSION = "2026b"
TZDATA_TARBALL_URL = "https://data.iana.org/time-zones/releases/tzdata2026b.tar.gz"
TZDATA_TARBALL_SHA256 = (
    "114543d9f19a6bfeb5bca43686aea173d38755a3db1f2eec112647ae92c6f544"
)
# (file name, SHA-256) kept identical to tools/tzgen/tzdata2026b/SHA256SUMS.
TZDATA_FILES = (
    "africa",
    "antarctica",
    "asia",
    "australasia",
    "backward",
    "etcetera",
    "europe",
    "factory",
    "northamerica",
    "southamerica",
    "zone.tab",
    "zone1970.tab",
    "version",
    "LICENSE",
)
MAIN_ZONE_FILES = (
    "africa",
    "antarctica",
    "asia",
    "australasia",
    "etcetera",
    "europe",
    "factory",
    "northamerica",
    "southamerica",
)
BACKWARD_FILE = "backward"
TAB_FILES = ("zone.tab", "zone1970.tab")

CLDR_RELEASE = "42"
CLDR_URL = (
    "https://raw.githubusercontent.com/unicode-org/cldr/release-42/"
    "common/supplemental/windowsZones.xml"
)
CLDR_SHA256 = "75fb0a4041124dfe487a39f5e30bd5adb90ed1040b047980db4593722c1d8ee1"

HERE = Path(__file__).resolve().parent
TZDATA_DIR = HERE / f"tzdata{TZDATA_VERSION}"
CLDR_XML = HERE / "cldr" / "windowsZones.xml"
REPO_ROOT = Path(__file__).resolve().parents[2]
DEFAULT_OUTPUT = REPO_ROOT / "libs" / "std" / "datetime" / "tz" / "tzdata.bin"

MAGIC = b"MTZ1"
FORMAT_VERSION = 1
HEADER_SIZE = 80
ZONE_RECORD_SIZE = 32
ALIAS_RECORD_SIZE = 12
TYPE_RECORD_SIZE = 12
TRANSITION_RECORD_SIZE = 10
FUTURE_RECORD_SIZE = 32
WINDOWS_RECORD_SIZE = 12
NO_FUTURE_RULE = 0xFFFF
EXPECTED_TZIF_VERSIONS = (b"2", b"3", b"4")

_EPOCH_ORDINAL = _dt.date(1970, 1, 1).toordinal()
_EPOCH = _dt.datetime(1970, 1, 1, tzinfo=_dt.timezone.utc)

# Sample zones whose verification counts are reported individually.
SAMPLE_ZONES = (
    "America/New_York",
    "Europe/London",
    "Asia/Shanghai",
    "Australia/Lord_Howe",
    "Pacific/Apia",
    "Africa/Monrovia",
    "Etc/UTC",
)

HEADER_STRUCT = struct.Struct("<4s19I")
ZONE_STRUCT = struct.Struct("<IHHIHHIIII")
ALIAS_STRUCT = struct.Struct("<IHHI")
TYPE_STRUCT = struct.Struct("<iIHBB")
TRANSITION_STRUCT = struct.Struct("<qH")
FUTURE_STRUCT = struct.Struct("<iiBBBBiBBBBiII")
WINDOWS_STRUCT = struct.Struct("<IHHI")


class GenError(RuntimeError):
    """Generation input or consistency failure (fatal)."""


class CheckError(RuntimeError):
    """Self-check failure (the produced table is inconsistent)."""


@dataclass(frozen=True)
class TZifType:
    utoff: int
    abbr: str
    is_dst: int


@dataclass(frozen=True)
class TzifZone:
    times: tuple[int, ...]
    indices: tuple[int, ...]
    types: tuple[TZifType, ...]
    footer: str


@dataclass(frozen=True)
class FutureRule:
    std_offset: int
    dst_offset: int
    has_dst: int
    # (month, week, weekday, local_seconds_of_day) or (0, 0, 0, 0) when fixed
    start: tuple[int, int, int, int]
    end: tuple[int, int, int, int]


@dataclass(frozen=True)
class ZoneEntry:
    name: str
    initial_type: int
    types: tuple[TZifType, ...]
    transitions: tuple[tuple[int, int], ...]  # (at_sec, local type index)
    future: FutureRule


# ---------------------------------------------------------------------------
# Input verification and source parsing
# ---------------------------------------------------------------------------


def sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as fh:
        for chunk in iter(lambda: fh.read(1 << 20), b""):
            digest.update(chunk)
    return digest.hexdigest()


def parse_manifest(path: Path) -> dict[str, str]:
    entries: dict[str, str] = {}
    for lineno, raw in enumerate(path.read_text(encoding="ascii").splitlines(), 1):
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        parts = line.split(None, 1)
        if len(parts) != 2 or not re.fullmatch(r"[0-9a-f]{64}", parts[0]):
            raise GenError(f"{path}:{lineno}: bad manifest line: {raw!r}")
        name = parts[1].strip().lstrip("*")
        if name in entries:
            raise GenError(f"{path}:{lineno}: duplicate entry {name}")
        entries[name] = parts[0]
    return entries


def verify_inputs() -> None:
    manifest_path = TZDATA_DIR / "SHA256SUMS"
    if not manifest_path.is_file():
        raise GenError(f"missing checksum manifest: {manifest_path}")
    manifest = parse_manifest(manifest_path)
    if set(manifest) != set(TZDATA_FILES):
        missing = sorted(set(TZDATA_FILES) - set(manifest))
        extra = sorted(set(manifest) - set(TZDATA_FILES))
        raise GenError(
            f"tzdata manifest file list mismatch (missing={missing}, extra={extra})"
        )
    for name in TZDATA_FILES:
        path = TZDATA_DIR / name
        if not path.is_file():
            raise GenError(f"missing vendored tzdata file: {path}")
        actual = sha256_file(path)
        if actual != manifest[name]:
            raise GenError(
                f"checksum mismatch for {path}: expected {manifest[name]}, got {actual}"
            )
    version = (TZDATA_DIR / "version").read_text(encoding="ascii").strip()
    if version != TZDATA_VERSION:
        raise GenError(
            f"{TZDATA_DIR / 'version'} is {version!r}, expected {TZDATA_VERSION!r}"
        )

    if not CLDR_XML.is_file():
        raise GenError(f"missing vendored CLDR file: {CLDR_XML}")
    actual = sha256_file(CLDR_XML)
    if actual != CLDR_SHA256:
        raise GenError(
            f"checksum mismatch for {CLDR_XML}: expected {CLDR_SHA256}, got {actual}"
        )
    cldr_manifest = CLDR_XML.parent / "SHA256SUMS"
    if not cldr_manifest.is_file():
        raise GenError(f"missing CLDR checksum manifest: {cldr_manifest}")
    cldr_entries = parse_manifest(cldr_manifest)
    if cldr_entries != {"windowsZones.xml": CLDR_SHA256}:
        raise GenError(f"unexpected CLDR manifest contents: {cldr_entries}")


def _read_tz_lines(path: Path):
    text = path.read_text(encoding="utf-8")
    for lineno, raw in enumerate(text.splitlines(), 1):
        if raw.startswith("#"):
            continue
        stripped_comment = raw.split("#", 1)[0]
        if not stripped_comment.strip():
            continue
        if raw[0] in " \t":
            # continuation of the preceding Zone record
            continue
        yield lineno, stripped_comment.split()


def parse_zone_source() -> tuple[list[str], dict[str, str]]:
    """Parse Zone and Link records from the vendored tzdata source files."""
    zones: list[str] = []
    links: dict[str, str] = {}
    seen_zone: set[str] = set()

    def add_link(target: str, alias: str, where: str) -> None:
        if alias in seen_zone:
            raise GenError(f"{where}: Link {alias} collides with Zone")
        if alias in links:
            raise GenError(f"{where}: duplicate Link {alias}")
        links[alias] = target

    for name in MAIN_ZONE_FILES:
        path = TZDATA_DIR / name
        for lineno, fields in _read_tz_lines(path):
            where = f"{path}:{lineno}"
            if fields[0] == "Zone":
                if len(fields) < 4:
                    raise GenError(f"{where}: malformed Zone line")
                zone = fields[1]
                if zone in seen_zone:
                    raise GenError(f"{where}: duplicate Zone {zone}")
                if zone in links:
                    raise GenError(f"{where}: Zone {zone} collides with Link")
                seen_zone.add(zone)
                zones.append(zone)
            elif fields[0] == "Rule":
                continue
            elif fields[0] == "Link":
                if len(fields) != 3:
                    raise GenError(f"{where}: malformed Link line")
                add_link(fields[1], fields[2], where)
            else:
                raise GenError(f"{where}: unexpected record {fields[0]!r}")

    backward = TZDATA_DIR / BACKWARD_FILE
    for lineno, fields in _read_tz_lines(backward):
        where = f"{backward}:{lineno}"
        if fields[0] == "Link":
            if len(fields) != 3:
                raise GenError(f"{where}: malformed Link line")
            add_link(fields[1], fields[2], where)
        elif fields[0] == "Zone":
            raise GenError(f"{where}: Zone in backward file")
        else:
            raise GenError(f"{where}: unexpected record {fields[0]!r}")

    if "Etc/UTC" not in seen_zone:
        raise GenError("Etc/UTC missing from Zone records")
    for zone in zones + list(links):
        if not zone.isascii():
            raise GenError(f"non-ASCII zone id: {zone!r}")

    # Resolve every Link through any chain to a canonical Zone.
    canonical = set(seen_zone)
    for alias, target in links.items():
        cur = target
        visited = {alias}
        while cur in links:
            if cur in visited:
                raise GenError(f"Link cycle starting at {alias}")
            visited.add(cur)
            cur = links[cur]
        if cur not in canonical:
            raise GenError(f"Link {alias} -> {target} does not reach a Zone")
    return zones, links


def resolve_link(name: str, zones: set[str], links: dict[str, str]) -> str | None:
    cur = name
    visited: set[str] = set()
    while cur in links:
        if cur in visited or cur in zones:
            return None
        visited.add(cur)
        cur = links[cur]
    return cur if cur in zones else None


def verify_tab_files(zones: set[str], links: dict[str, str]) -> None:
    for name in TAB_FILES:
        path = TZDATA_DIR / name
        for lineno, raw in enumerate(path.read_text(encoding="utf-8").splitlines(), 1):
            if not raw or raw.startswith("#"):
                continue
            fields = raw.split("\t")
            if len(fields) < 3:
                raise GenError(f"{path}:{lineno}: malformed tab line")
            tzid = fields[2]
            if resolve_link(tzid, zones, links) is None:
                raise GenError(f"{path}:{lineno}: unknown zone id {tzid}")


# ---------------------------------------------------------------------------
# zic compilation
# ---------------------------------------------------------------------------


def find_zic(cli_value: str | None) -> str:
    candidates: list[str] = []
    if cli_value:
        candidates.append(cli_value)
    else:
        env = os.environ.get("ZIC")
        if env:
            candidates.append(env)
        found = shutil.which("zic")
        if found:
            candidates.append(found)
        candidates.extend(
            [
                r"C:\msys64\usr\bin\zic.exe",
                "/usr/sbin/zic",
                "/usr/bin/zic",
            ]
        )
    for candidate in candidates:
        if Path(candidate).is_file():
            return str(Path(candidate))
    raise GenError(
        "zic not found; install tzcode 2026b zic or pass --zic / set ZIC"
    )


def get_zic_version(zic: str) -> str:
    proc = subprocess.run(
        [zic, "--version"], capture_output=True, text=True, check=False
    )
    if proc.returncode != 0:
        raise GenError(f"{zic} --version failed: {proc.stderr.strip()}")
    version = (proc.stdout or proc.stderr).strip().splitlines()
    if not version:
        raise GenError(f"{zic} --version produced no output")
    text = version[0].strip()
    if TZDATA_VERSION not in text:
        raise GenError(
            f"zic version {text!r} does not contain tzdata version {TZDATA_VERSION!r}"
        )
    return text


def compile_tzdata(zic: str, outdir: Path) -> None:
    sources = [
        str(TZDATA_DIR / name).replace("\\", "/")
        for name in (*MAIN_ZONE_FILES, BACKWARD_FILE)
    ]
    cmd = [
        zic,
        "-b",
        "slim",
        "-d",
        str(outdir).replace("\\", "/"),
        *sources,
    ]
    proc = subprocess.run(
        cmd, cwd=str(TZDATA_DIR), capture_output=True, text=True, check=False
    )
    if proc.returncode != 0:
        raise GenError(
            f"zic failed ({proc.returncode}): {proc.stderr.strip() or proc.stdout.strip()}"
        )
    if proc.stderr.strip():
        raise GenError(f"zic emitted diagnostics: {proc.stderr.strip()}")


# ---------------------------------------------------------------------------
# TZif parsing
# ---------------------------------------------------------------------------


def _tzif_header(blob: bytes, off: int) -> tuple[bytes, tuple[int, ...]]:
    if blob[off : off + 4] != b"TZif":
        raise GenError("bad TZif magic")
    version = blob[off + 4 : off + 5]
    counts = struct.unpack_from(">6I", blob, off + 20)
    return version, counts


def _tzif_block_size(counts: tuple[int, ...], time_size: int) -> int:
    isutcnt, isstdcnt, leapcnt, timecnt, typecnt, charcnt = counts
    return (
        timecnt * time_size
        + timecnt
        + typecnt * 6
        + charcnt
        + leapcnt * (time_size + 4)
        + isstdcnt
        + isutcnt
    )


def parse_tzif(blob: bytes, name: str) -> TzifZone:
    version1, counts1 = _tzif_header(blob, 0)
    if version1 not in EXPECTED_TZIF_VERSIONS:
        raise GenError(f"{name}: unsupported TZif version {version1!r}")
    off = 44 + _tzif_block_size(counts1, 4)
    version2, counts = _tzif_header(blob, off)
    if version2 != version1:
        raise GenError(f"{name}: TZif header version mismatch")
    off += 44
    isutcnt, isstdcnt, leapcnt, timecnt, typecnt, charcnt = counts
    if typecnt == 0 or typecnt > 0xFFFF:
        raise GenError(f"{name}: bad TZif typecnt {typecnt}")

    times = struct.unpack_from(f">{timecnt}q", blob, off) if timecnt else ()
    off += 8 * timecnt
    indices = tuple(blob[off : off + timecnt])
    off += timecnt
    if any(idx >= typecnt for idx in indices):
        raise GenError(f"{name}: transition type index out of range")

    raw_types = []
    for _ in range(typecnt):
        utoff, is_dst, abbr_index = struct.unpack_from(">iBB", blob, off)
        off += 6
        if is_dst not in (0, 1):
            raise GenError(f"{name}: bad is_dst flag {is_dst}")
        if abbr_index >= charcnt:
            raise GenError(f"{name}: abbreviation index out of range")
        raw_types.append((utoff, is_dst, abbr_index))

    abbrs = blob[off : off + charcnt]
    off += charcnt

    types = []
    for utoff, is_dst, abbr_index in raw_types:
        end = abbrs.find(b"\x00", abbr_index)
        if end < 0:
            raise GenError(f"{name}: unterminated abbreviation")
        try:
            abbr = abbrs[abbr_index:end].decode("ascii")
        except UnicodeDecodeError as exc:
            raise GenError(f"{name}: non-ASCII abbreviation") from exc
        if not abbr:
            raise GenError(f"{name}: empty abbreviation")
        types.append(TZifType(utoff=utoff, abbr=abbr, is_dst=is_dst))

    off += leapcnt * 12 + isstdcnt + isutcnt
    footer_bytes = blob[off:]
    if not footer_bytes.startswith(b"\n") or not footer_bytes.endswith(b"\n"):
        raise GenError(f"{name}: malformed TZif footer {footer_bytes!r}")
    inner = footer_bytes[1:-1]
    if b"\n" in inner:
        raise GenError(f"{name}: malformed TZif footer {footer_bytes!r}")
    try:
        footer = inner.decode("ascii")
    except UnicodeDecodeError as exc:
        raise GenError(f"{name}: non-ASCII TZif footer") from exc
    if not footer:
        raise GenError(f"{name}: empty TZif footer")

    if len(times) > 1 and any(
        times[i] >= times[i + 1] for i in range(len(times) - 1)
    ):
        raise GenError(f"{name}: TZif transitions not strictly ascending")
    if any(t <= -(1 << 59) for t in times):
        # zic -b slim emits no sentinel "big bang" transitions for 2026b.
        raise GenError(f"{name}: unexpected sentinel transition in TZif")

    return TzifZone(
        times=tuple(times),
        indices=indices,
        types=tuple(types),
        footer=footer,
    )


# ---------------------------------------------------------------------------
# POSIX TZ footer parsing
# ---------------------------------------------------------------------------


def _parse_tz_abbr(s: str, i: int) -> tuple[str, int]:
    if i < len(s) and s[i] == "<":
        end = s.find(">", i + 1)
        if end < 0:
            raise GenError(f"unterminated quoted abbreviation in footer {s!r}")
        name = s[i + 1 : end]
        if not name or any(not (c.isalnum() or c in "+-") for c in name):
            raise GenError(f"bad quoted abbreviation in footer {s!r}")
        return name, end + 1
    match = re.match(r"[A-Za-z]{3,}", s[i:])
    if not match:
        raise GenError(f"bad abbreviation in footer {s!r} at {i}")
    return match.group(0), i + len(match.group(0))


def _parse_tz_hms(s: str, i: int, max_hours: int) -> tuple[int, int]:
    match = re.match(r"([+-]?)(\d{1,3})(?::(\d{2})(?::(\d{2}))?)?", s[i:])
    if not match:
        raise GenError(f"bad time value in footer {s!r} at {i}")
    sign = -1 if match.group(1) == "-" else 1
    hh = int(match.group(2))
    mm = int(match.group(3) or 0)
    ss = int(match.group(4) or 0)
    if hh > max_hours or mm >= 60 or ss >= 60:
        raise GenError(f"out-of-range time value in footer {s!r}")
    return sign * (hh * 3600 + mm * 60 + ss), i + match.end()


def _parse_posix_rule(s: str, i: int) -> tuple[tuple[int, int, int, int], int]:
    match = re.match(r"M(\d{1,2})\.(\d)\.(\d)", s[i:])
    if not match:
        raise GenError(
            f"unsupported footer rule (only M<month>.<week>.<weekday> is supported): {s!r}"
        )
    month = int(match.group(1))
    week = int(match.group(2))
    weekday = int(match.group(3))
    if not (1 <= month <= 12 and 1 <= week <= 5 and 0 <= weekday <= 6):
        raise GenError(f"out-of-range M rule in footer {s!r}")
    i += match.end()
    if i < len(s) and s[i] == "/":
        time_sec, i = _parse_tz_hms(s, i + 1, 167)
    else:
        time_sec = 7200
    return (month, week, weekday, time_sec), i


def parse_footer(footer: str) -> FutureRule:
    """Parse a POSIX TZ footer into east-positive offsets and M rules."""
    i = 0
    _std_abbr, i = _parse_tz_abbr(footer, i)
    std_posix, i = _parse_tz_hms(footer, i, 24)
    std_east = -std_posix
    if i == len(footer):
        return FutureRule(
            std_offset=std_east,
            dst_offset=0,
            has_dst=0,
            start=(0, 0, 0, 0),
            end=(0, 0, 0, 0),
        )

    _dst_abbr, i = _parse_tz_abbr(footer, i)
    if i < len(footer) and footer[i] != ",":
        dst_posix, i = _parse_tz_hms(footer, i, 24)
    else:
        # POSIX default: DST is one hour ahead of standard time.
        dst_posix = std_posix - 3600
    dst_east = -dst_posix
    if i >= len(footer) or footer[i] != ",":
        raise GenError(f"missing rule pair in footer {footer!r}")
    i += 1
    start, i = _parse_posix_rule(footer, i)
    if i >= len(footer) or footer[i] != ",":
        raise GenError(f"missing end rule in footer {footer!r}")
    i += 1
    end, i = _parse_posix_rule(footer, i)
    if i != len(footer):
        raise GenError(f"trailing text in footer {footer!r}: {footer[i:]!r}")
    return FutureRule(
        std_offset=std_east,
        dst_offset=dst_east,
        has_dst=1,
        start=start,
        end=end,
    )


def validate_footer_against_tzif(name: str, tzif: TzifZone, rule: FutureRule) -> None:
    """The TZif type in effect after the last transition must agree with the footer."""
    last = tzif.types[tzif.indices[-1] if tzif.times else 0]
    if rule.has_dst:
        if last.utoff not in (rule.std_offset, rule.dst_offset):
            raise GenError(
                f"{name}: last TZif offset {last.utoff} matches neither footer "
                f"std={rule.std_offset} nor dst={rule.dst_offset} ({tzif.footer!r})"
            )
        if last.utoff == rule.dst_offset and last.is_dst != 1:
            raise GenError(f"{name}: last type has DST offset but is_dst=0")
        if last.utoff == rule.std_offset and last.is_dst != 0:
            raise GenError(f"{name}: last type has std offset but is_dst=1")
    else:
        if last.utoff != rule.std_offset or last.is_dst != 0:
            raise GenError(
                f"{name}: last TZif type ({last.utoff}, is_dst={last.is_dst}) does "
                f"not match fixed footer offset {rule.std_offset} ({tzif.footer!r})"
            )


# ---------------------------------------------------------------------------
# CLDR Windows zones
# ---------------------------------------------------------------------------


def parse_windows_zones(
    zones: set[str], links: dict[str, str], zone_index: dict[str, int]
) -> tuple[list[tuple[str, int]], list[tuple[str, str]]]:
    try:
        root = ET.parse(CLDR_XML).getroot()
    except ET.ParseError as exc:
        raise GenError(f"cannot parse {CLDR_XML}: {exc}") from exc
    kept: dict[str, int] = {}
    dropped: list[tuple[str, str]] = []
    for elem in root.iter():
        tag = elem.tag.rsplit("}", 1)[-1]
        if tag != "mapZone" or elem.get("territory") != "001":
            continue
        key = elem.get("other")
        type_attr = elem.get("type")
        if not key or not type_attr:
            raise GenError(f"malformed mapZone in {CLDR_XML}: {elem.attrib}")
        resolved = None
        for candidate in type_attr.split():
            zone = resolve_link(candidate, zones, links)
            if zone is not None:
                resolved = zone
                break
        if resolved is None:
            dropped.append((key, type_attr))
            continue
        if key in kept:
            raise GenError(f"duplicate territory=\"001\" Windows key {key!r}")
        kept[key] = zone_index[resolved]
    if not kept:
        raise GenError(f"no territory=\"001\" mappings parsed from {CLDR_XML}")
    entries = sorted(kept.items(), key=lambda item: item[0].encode("utf-8"))
    return entries, dropped


# ---------------------------------------------------------------------------
# Building MTZ1
# ---------------------------------------------------------------------------


class StringPool:
    def __init__(self) -> None:
        self.buf = bytearray()
        self._offsets: dict[bytes, int] = {}

    def intern(self, text: str) -> tuple[int, int]:
        blob = text.encode("utf-8")
        if not blob:
            raise GenError("empty string in string pool")
        if len(blob) > 0xFFFF:
            raise GenError(f"string too long for u16 length: {text!r}")
        off = self._offsets.get(blob)
        if off is None:
            off = len(self.buf)
            self._offsets[blob] = off
            self.buf.extend(blob)
        return off, len(blob)


def build_model(
    zic_override: str | None = None,
):
    verify_inputs()
    zone_names, links = parse_zone_source()
    zone_set = set(zone_names)
    verify_tab_files(zone_set, links)

    zic = find_zic(zic_override)
    zic_version = get_zic_version(zic)
    tmpdir = Path(tempfile.mkdtemp(prefix="tzgen-"))
    try:
        compile_tzdata(zic, tmpdir)
        compiled = {
            p.relative_to(tmpdir).as_posix(): p
            for p in tmpdir.rglob("*")
            if p.is_file()
        }
        expected_names = zone_set | set(links)
        if set(compiled) != expected_names:
            missing = sorted(expected_names - set(compiled))
            extra = sorted(set(compiled) - expected_names)
            raise GenError(
                f"zic output mismatch (missing={missing[:10]}, extra={extra[:10]})"
            )
        if any(name.startswith(("posix/", "right/")) for name in compiled):
            raise GenError("zic produced posix/ or right/ copies")

        entries: list[ZoneEntry] = []
        for name in sorted(zone_names, key=lambda n: n.encode("utf-8")):
            tzif = parse_tzif(compiled[name].read_bytes(), name)
            rule = parse_footer(tzif.footer)
            validate_footer_against_tzif(name, tzif, rule)
            transitions = tuple(
                zip(tzif.times, tzif.indices)
            )
            entries.append(
                ZoneEntry(
                    name=name,
                    initial_type=0,
                    types=tzif.types,
                    transitions=transitions,
                    future=rule,
                )
            )
    finally:
        shutil.rmtree(tmpdir, ignore_errors=True)

    zone_index = {entry.name: i for i, entry in enumerate(entries)}
    # Alias names sorted by bytes, each pointing at the canonical zone index.
    alias_pairs = [
        (alias, resolve_link(alias, zone_set, links))
        for alias in sorted(links, key=lambda n: n.encode("utf-8"))
    ]
    aliases: list[tuple[str, int]] = []
    for alias, target in alias_pairs:
        assert target is not None
        aliases.append((alias, zone_index[target]))

    windows, dropped = parse_windows_zones(zone_set, links, zone_index)
    return entries, links, aliases, windows, dropped, zic_version


def build_bytes(
    entries: list[ZoneEntry],
    aliases: list[tuple[str, int]],
    windows: list[tuple[str, int]],
    version: str,
) -> bytes:
    zone_count = len(entries)
    alias_count = len(aliases)
    future_count = zone_count  # one future rule record per zone
    windows_count = len(windows)

    pool = StringPool()
    # Deterministic intern order: version, zone names, alias names, Windows keys.
    pool.intern(version)
    for entry in entries:
        pool.intern(entry.name)
    for alias, _ in aliases:
        pool.intern(alias)
    for key, _ in windows:
        pool.intern(key)
    for entry in entries:
        for tz_type in entry.types:
            pool.intern(tz_type.abbr)

    type_count = sum(len(entry.types) for entry in entries)
    transition_count = sum(len(entry.transitions) for entry in entries)

    if zone_count > 0xFFFFFFFF or alias_count > 0xFFFFFFFF:
        raise GenError("table count overflow")
    if type_count > 0xFFFFFFFF or transition_count > 0xFFFFFFFF:
        raise GenError("table count overflow")
    if windows_count > 0xFFFFFFFF:
        raise GenError("table count overflow")
    if future_count > 0xFFFE:
        raise GenError("future rule count cannot be indexed with u16")

    zone_table_offset = HEADER_SIZE
    alias_table_offset = zone_table_offset + ZONE_RECORD_SIZE * zone_count
    type_table_offset = alias_table_offset + ALIAS_RECORD_SIZE * alias_count
    transition_table_offset = type_table_offset + TYPE_RECORD_SIZE * type_count
    future_table_offset = transition_table_offset + TRANSITION_RECORD_SIZE * transition_count
    windows_table_offset = future_table_offset + FUTURE_RECORD_SIZE * future_count
    string_pool_offset = windows_table_offset + WINDOWS_RECORD_SIZE * windows_count
    string_pool_size = len(pool.buf)
    total_size = string_pool_offset + string_pool_size
    if total_size > 0xFFFFFFFF:
        raise GenError("output exceeds u32 offset range")

    version_offset, version_length = pool.intern(version)

    out = bytearray()
    out.extend(
        HEADER_STRUCT.pack(
            MAGIC,
            FORMAT_VERSION,
            zone_count,
            alias_count,
            type_count,
            transition_count,
            future_count,
            string_pool_offset,
            string_pool_size,
            zone_table_offset,
            alias_table_offset,
            type_table_offset,
            transition_table_offset,
            future_table_offset,
            windows_table_offset,
            windows_count,
            version_offset,
            version_length,
            total_size,
            0,
        )
    )
    assert len(out) == HEADER_SIZE

    zone_records = bytearray()
    type_records = bytearray()
    transition_records = bytearray()
    future_records = bytearray()
    global_type_start = 0
    global_transition_start = 0

    for zone_index, entry in enumerate(entries):
        type_count_local = len(entry.types)
        transition_count_local = len(entry.transitions)
        if type_count_local == 0 or type_count_local > 0xFFFF:
            raise GenError(f"{entry.name}: type_count out of range")
        if len(entry.transitions) > 0xFFFFFFFF:
            raise GenError(f"{entry.name}: transition_count out of range")
        if not (0 <= entry.initial_type < type_count_local):
            raise GenError(f"{entry.name}: initial_type out of range")

        name_offset, name_length = pool.intern(entry.name)
        zone_records.extend(
            ZONE_STRUCT.pack(
                name_offset,
                name_length,
                entry.initial_type,
                global_type_start,
                type_count_local,
                zone_index,
                global_transition_start,
                transition_count_local,
                0,
                0,
            )
        )
        global_type_start += type_count_local

        for tz_type in entry.types:
            abbr_offset, abbr_length = pool.intern(tz_type.abbr)
            if not (-86400 < tz_type.utoff < 86400):
                raise GenError(f"{entry.name}: utoff out of range")
            type_records.extend(
                TYPE_STRUCT.pack(
                    tz_type.utoff,
                    abbr_offset,
                    abbr_length,
                    tz_type.is_dst,
                    0,
                )
            )

        prev_at = None
        for at_sec, local_index in entry.transitions:
            if not (0 <= local_index < type_count_local):
                raise GenError(f"{entry.name}: local transition type out of range")
            if prev_at is not None and at_sec <= prev_at:
                raise GenError(f"{entry.name}: transitions not strictly ascending")
            prev_at = at_sec
            transition_records.extend(
                TRANSITION_STRUCT.pack(at_sec, local_index)
            )
        global_transition_start += transition_count_local

        rule = entry.future
        start_month, start_week, start_weekday, start_time = rule.start
        end_month, end_week, end_weekday, end_time = rule.end
        future_records.extend(
            FUTURE_STRUCT.pack(
                rule.std_offset,
                rule.dst_offset,
                rule.has_dst,
                start_month,
                start_week,
                start_weekday,
                start_time,
                end_month,
                end_week,
                end_weekday,
                0,
                end_time,
                0,
                0,
            )
        )

    alias_records = bytearray()
    for alias, zone_index in aliases:
        alias_offset, alias_length = pool.intern(alias)
        alias_records.extend(
            ALIAS_STRUCT.pack(alias_offset, alias_length, 0, zone_index)
        )

    windows_records = bytearray()
    for key, zone_index in windows:
        key_offset, key_length = pool.intern(key)
        windows_records.extend(
            WINDOWS_STRUCT.pack(key_offset, key_length, 0, zone_index)
        )

    assert len(zone_records) == ZONE_RECORD_SIZE * zone_count
    assert len(alias_records) == ALIAS_RECORD_SIZE * alias_count
    assert len(type_records) == TYPE_RECORD_SIZE * type_count
    assert len(transition_records) == TRANSITION_RECORD_SIZE * transition_count
    assert len(future_records) == FUTURE_RECORD_SIZE * future_count
    assert len(windows_records) == WINDOWS_RECORD_SIZE * windows_count

    out.extend(zone_records)
    out.extend(alias_records)
    out.extend(type_records)
    out.extend(transition_records)
    out.extend(future_records)
    out.extend(windows_records)
    out.extend(pool.buf)
    assert len(out) == total_size, (len(out), total_size)
    return bytes(out)


# ---------------------------------------------------------------------------
# Independent read-back parser and self-check
# ---------------------------------------------------------------------------


@dataclass(frozen=True)
class ParsedZone:
    name: str
    initial_type: int
    type_start: int
    type_count: int
    future_rule_index: int
    transition_start: int
    transition_count: int


@dataclass(frozen=True)
class ParsedTable:
    version: str
    zones: tuple[ParsedZone, ...]
    zone_by_name: dict[str, ParsedZone]
    aliases: dict[str, int]
    types: tuple[tuple[int, str, int], ...]  # (utoff, abbr, is_dst)
    transitions: tuple[tuple[int, int], ...]  # (at_sec, local idx)
    futures: tuple[FutureRule, ...]
    windows: tuple[tuple[str, int], ...]


def _pool_str(pool: bytes, offset: int, length: int, what: str) -> str:
    if length == 0:
        raise CheckError(f"{what}: empty string reference")
    if offset + length > len(pool):
        raise CheckError(f"{what}: string reference out of pool bounds")
    raw = pool[offset : offset + length]
    try:
        text = raw.decode("utf-8")
    except UnicodeDecodeError as exc:
        raise CheckError(f"{what}: invalid UTF-8 in string pool") from exc
    if not text:
        raise CheckError(f"{what}: empty string")
    return text


def verify_and_parse(data: bytes) -> ParsedTable:
    if len(data) < HEADER_SIZE:
        raise CheckError("table shorter than header")
    fields = HEADER_STRUCT.unpack_from(data, 0)
    (
        magic,
        format_version,
        zone_count,
        alias_count,
        type_count,
        transition_count,
        future_count,
        string_pool_offset,
        string_pool_size,
        zone_table_offset,
        alias_table_offset,
        type_table_offset,
        transition_table_offset,
        future_table_offset,
        windows_table_offset,
        windows_count,
        version_offset,
        version_length,
        total_size,
        reserved,
    ) = fields
    if magic != MAGIC:
        raise CheckError(f"bad magic {magic!r}")
    if format_version != FORMAT_VERSION:
        raise CheckError(f"bad format version {format_version}")
    if reserved != 0:
        raise CheckError("header reserved field is not zero")
    if total_size != len(data):
        raise CheckError(
            f"total_size {total_size} != actual length {len(data)}"
        )

    # Offsets: exact contiguous layout, no gaps or overlaps.
    expected = {
        "zone_table_offset": HEADER_SIZE,
        "alias_table_offset": HEADER_SIZE + ZONE_RECORD_SIZE * zone_count,
    }
    expected["type_table_offset"] = (
        expected["alias_table_offset"] + ALIAS_RECORD_SIZE * alias_count
    )
    expected["transition_table_offset"] = (
        expected["type_table_offset"] + TYPE_RECORD_SIZE * type_count
    )
    expected["future_table_offset"] = (
        expected["transition_table_offset"]
        + TRANSITION_RECORD_SIZE * transition_count
    )
    expected["windows_table_offset"] = (
        expected["future_table_offset"] + FUTURE_RECORD_SIZE * future_count
    )
    expected["string_pool_offset"] = (
        expected["windows_table_offset"] + WINDOWS_RECORD_SIZE * windows_count
    )
    actual = {
        "zone_table_offset": zone_table_offset,
        "alias_table_offset": alias_table_offset,
        "type_table_offset": type_table_offset,
        "transition_table_offset": transition_table_offset,
        "future_table_offset": future_table_offset,
        "windows_table_offset": windows_table_offset,
        "string_pool_offset": string_pool_offset,
    }
    for key, value in expected.items():
        if actual[key] != value:
            raise CheckError(
                f"{key} {actual[key]} != expected {value}"
            )
    if string_pool_offset + string_pool_size != total_size:
        raise CheckError("string pool does not end at total_size")

    pool = data[string_pool_offset:total_size]

    if future_count != zone_count:
        raise CheckError(
            f"future_rule_count {future_count} != zone_count {zone_count}"
        )

    # Version string.
    version = _pool_str(pool, version_offset, version_length, "version string")
    if version != TZDATA_VERSION:
        raise CheckError(f"version string {version!r} != {TZDATA_VERSION!r}")

    # Zone records.
    zones: list[ParsedZone] = []
    zone_by_name: dict[str, ParsedZone] = {}
    prev_name: bytes | None = None
    expected_type_start = 0
    expected_transition_start = 0
    seen_future: set[int] = set()
    for i in range(zone_count):
        off = zone_table_offset + i * ZONE_RECORD_SIZE
        (
            name_offset,
            name_length,
            initial_type,
            type_start,
            z_type_count,
            future_index,
            transition_start,
            z_transition_count,
            res0,
            res1,
        ) = ZONE_STRUCT.unpack_from(data, off)
        if res0 != 0 or res1 != 0:
            raise CheckError(f"zone[{i}]: reserved fields not zero")
        name = _pool_str(pool, name_offset, name_length, f"zone[{i}] name")
        if not name.isascii():
            raise CheckError(f"zone[{i}]: non-ASCII name {name!r}")
        if not name_length or name_length > 0xFFFF:
            raise CheckError(f"zone[{i}]: bad name length")
        name_bytes = name.encode("utf-8")
        if prev_name is not None and name_bytes <= prev_name:
            raise CheckError(f"zone[{i}]: names not strictly sorted ({name!r})")
        prev_name = name_bytes
        if z_type_count == 0:
            raise CheckError(f"zone {name}: type_count is zero")
        if type_start != expected_type_start:
            raise CheckError(f"zone {name}: type slice not contiguous")
        expected_type_start += z_type_count
        if transition_start != expected_transition_start:
            raise CheckError(f"zone {name}: transition slice not contiguous")
        expected_transition_start += z_transition_count
        if not (0 <= initial_type < z_type_count):
            raise CheckError(f"zone {name}: initial_type out of range")
        if future_index == NO_FUTURE_RULE or future_index >= future_count:
            raise CheckError(f"zone {name}: bad future_rule_index {future_index}")
        if future_index in seen_future:
            raise CheckError(f"zone {name}: duplicate future_rule_index")
        seen_future.add(future_index)
        entry = ParsedZone(
            name=name,
            initial_type=initial_type,
            type_start=type_start,
            type_count=z_type_count,
            future_rule_index=future_index,
            transition_start=transition_start,
            transition_count=z_transition_count,
        )
        zones.append(entry)
        zone_by_name[name] = entry
    if expected_type_start != type_count:
        raise CheckError("zone type slices do not cover type table")
    if expected_transition_start != transition_count:
        raise CheckError("zone transition slices do not cover transition table")
    if "Etc/UTC" not in zone_by_name:
        raise CheckError("Etc/UTC missing from zone table")

    # Type records.
    types: list[tuple[int, str, int]] = []
    for i in range(type_count):
        off = type_table_offset + i * TYPE_RECORD_SIZE
        utoff, abbr_offset, abbr_length, is_dst, res = TYPE_STRUCT.unpack_from(
            data, off
        )
        if res != 0:
            raise CheckError(f"type[{i}]: reserved not zero")
        if is_dst not in (0, 1):
            raise CheckError(f"type[{i}]: bad is_dst {is_dst}")
        if not (-86400 < utoff < 86400):
            raise CheckError(f"type[{i}]: utoff out of range {utoff}")
        abbr = _pool_str(pool, abbr_offset, abbr_length, f"type[{i}] abbr")
        if not abbr.isascii():
            raise CheckError(f"type[{i}]: non-ASCII abbreviation")
        types.append((utoff, abbr, is_dst))

    # Transition records.
    transitions: list[tuple[int, int]] = []
    for zone in zones:
        prev_at: int | None = None
        for j in range(zone.transition_count):
            off = (
                transition_table_offset
                + (zone.transition_start + j) * TRANSITION_RECORD_SIZE
            )
            at_sec, local_type_index = TRANSITION_STRUCT.unpack_from(data, off)
            if local_type_index >= zone.type_count:
                raise CheckError(
                    f"zone {zone.name}: transition type index out of range"
                )
            if prev_at is not None and at_sec <= prev_at:
                raise CheckError(
                    f"zone {zone.name}: transitions not strictly ascending"
                )
            prev_at = at_sec
            transitions.append((at_sec, local_type_index))

    # Alias records.
    aliases: dict[str, int] = {}
    prev_alias: bytes | None = None
    for i in range(alias_count):
        off = alias_table_offset + i * ALIAS_RECORD_SIZE
        alias_offset, alias_length, res, zone_index = ALIAS_STRUCT.unpack_from(
            data, off
        )
        if res != 0:
            raise CheckError(f"alias[{i}]: reserved not zero")
        if zone_index >= zone_count:
            raise CheckError(f"alias[{i}]: zone_index out of range")
        alias = _pool_str(pool, alias_offset, alias_length, f"alias[{i}] name")
        if not alias.isascii():
            raise CheckError(f"alias[{i}]: non-ASCII name {alias!r}")
        alias_bytes = alias.encode("utf-8")
        if prev_alias is not None and alias_bytes <= prev_alias:
            raise CheckError(f"alias[{i}]: names not strictly sorted ({alias!r})")
        prev_alias = alias_bytes
        if alias in zone_by_name:
            raise CheckError(f"alias {alias!r} collides with a zone name")
        aliases[alias] = zone_index

    # Future rule records.
    futures: list[FutureRule] = []
    for i in range(future_count):
        off = future_table_offset + i * FUTURE_RECORD_SIZE
        (
            std_offset,
            dst_offset,
            has_dst,
            start_month,
            start_week,
            start_weekday,
            start_time,
            end_month,
            end_week,
            end_weekday,
            res0,
            end_time,
            res1,
            res2,
        ) = FUTURE_STRUCT.unpack_from(data, off)
        if res0 != 0 or res1 != 0 or res2 != 0:
            raise CheckError(f"future[{i}]: reserved fields not zero")
        if has_dst not in (0, 1):
            raise CheckError(f"future[{i}]: bad has_dst {has_dst}")
        if not (-86400 < std_offset < 86400):
            raise CheckError(f"future[{i}]: std_offset out of range")
        if has_dst:
            if not (-86400 < dst_offset < 86400):
                raise CheckError(f"future[{i}]: dst_offset out of range")
            if std_offset == dst_offset:
                raise CheckError(f"future[{i}]: DST offset equals standard offset")
            if not (1 <= start_month <= 12 and 1 <= start_week <= 5):
                raise CheckError(f"future[{i}]: bad start month/week")
            if not (0 <= start_weekday <= 6):
                raise CheckError(f"future[{i}]: bad start weekday")
            if not (1 <= end_month <= 12 and 1 <= end_week <= 5):
                raise CheckError(f"future[{i}]: bad end month/week")
            if not (0 <= end_weekday <= 6):
                raise CheckError(f"future[{i}]: bad end weekday")
            if not (-7 * 86400 < start_time < 8 * 86400):
                raise CheckError(f"future[{i}]: start_time out of range")
            if not (-7 * 86400 < end_time < 8 * 86400):
                raise CheckError(f"future[{i}]: end_time out of range")
        else:
            if dst_offset != 0:
                raise CheckError(f"future[{i}]: fixed rule has nonzero dst_offset")
            if (start_month, start_week, start_weekday, start_time) != (0, 0, 0, 0):
                raise CheckError(f"future[{i}]: fixed rule has nonzero start")
            if (end_month, end_week, end_weekday, end_time) != (0, 0, 0, 0):
                raise CheckError(f"future[{i}]: fixed rule has nonzero end")
        futures.append(
            FutureRule(
                std_offset=std_offset,
                dst_offset=dst_offset,
                has_dst=has_dst,
                start=(start_month, start_week, start_weekday, start_time),
                end=(end_month, end_week, end_weekday, end_time),
            )
        )

    # Windows records.
    windows: list[tuple[str, int]] = []
    prev_key: bytes | None = None
    for i in range(windows_count):
        off = windows_table_offset + i * WINDOWS_RECORD_SIZE
        key_offset, key_length, res, zone_index = WINDOWS_STRUCT.unpack_from(
            data, off
        )
        if res != 0:
            raise CheckError(f"windows[{i}]: reserved not zero")
        if zone_index >= zone_count:
            raise CheckError(f"windows[{i}]: zone_index out of range")
        key = _pool_str(pool, key_offset, key_length, f"windows[{i}] key")
        key_bytes = key.encode("utf-8")
        if prev_key is not None and key_bytes <= prev_key:
            raise CheckError(f"windows[{i}]: keys not strictly sorted ({key!r})")
        prev_key = key_bytes
        windows.append((key, zone_index))

    return ParsedTable(
        version=version,
        zones=tuple(zones),
        zone_by_name=zone_by_name,
        aliases=aliases,
        types=tuple(types),
        transitions=tuple(transitions),
        futures=tuple(futures),
        windows=tuple(windows),
    )


def resolve_table_zone(table: ParsedTable, zone_id: str) -> ParsedZone | None:
    zone = table.zone_by_name.get(zone_id)
    if zone is not None:
        return zone
    index = table.aliases.get(zone_id)
    if index is None:
        return None
    return table.zones[index]


def _rule_day(year: int, month: int, week: int, weekday: int) -> int:
    dim = calendar.monthrange(year, month)[1]
    first_wday = (_dt.date(year, month, 1).weekday() + 1) % 7  # Sunday = 0
    day = 1 + (weekday - first_wday) % 7 + 7 * (week - 1)
    if day > dim:
        if week != 5:
            raise CheckError("M rule week exceeds month")
        day -= 7
    if not (1 <= day <= dim):
        raise CheckError("M rule day out of range")
    return day


def _rule_instant_utc(
    year: int, rule: tuple[int, int, int, int], offset: int
) -> int:
    month, week, weekday, time_sec = rule
    day = _rule_day(year, month, week, weekday)
    days = _dt.date(year, month, day).toordinal() - _EPOCH_ORDINAL
    return days * 86400 + time_sec - offset


def _utc_year(t: int) -> int:
    return (_EPOCH + _dt.timedelta(seconds=t)).year


def eval_future(rule: FutureRule, t: int) -> tuple[int, bool]:
    if not rule.has_dst:
        return rule.std_offset, False
    year = _utc_year(t)
    start_utc = _rule_instant_utc(year, rule.start, rule.std_offset)
    end_utc = _rule_instant_utc(year, rule.end, rule.dst_offset)
    if start_utc < end_utc:
        is_dst = start_utc <= t < end_utc
    else:
        is_dst = t >= start_utc or t < end_utc
    return (rule.dst_offset if is_dst else rule.std_offset), is_dst


def eval_table_at(
    table: ParsedTable, zone: ParsedZone, t: int
) -> tuple[int, bool, str]:
    """Evaluate offset_at/is_dst_at per spec §3.3; returns (utoff, is_dst, abbr)."""
    rule = table.futures[zone.future_rule_index]
    if zone.transition_count == 0:
        # No transitions: initial type for fixed zones; the footer rule still
        # owns any DST schedule (none exist in 2026b for transitionless zones).
        utoff, abbr, is_dst = table.types[zone.type_start + zone.initial_type]
        if rule.has_dst:
            roff, rdst = eval_future(rule, t)
            return roff, rdst, abbr
        return utoff, bool(is_dst), abbr

    base = zone.transition_start
    count = zone.transition_count
    last_at = table.transitions[base + count - 1][0]
    if t > last_at:
        roff, rdst = eval_future(rule, t)
        return roff, rdst, ""

    lo, hi = 0, count
    while lo < hi:
        mid = (lo + hi) // 2
        if table.transitions[base + mid][0] <= t:
            lo = mid + 1
        else:
            hi = mid
    if lo == 0:
        local_index = zone.initial_type
    else:
        local_index = table.transitions[base + lo - 1][1]
    utoff, abbr, is_dst = table.types[zone.type_start + local_index]
    return utoff, bool(is_dst), abbr


def _zoneinfo_state(zi, t: int) -> tuple[int, bool]:
    utc_dt = _EPOCH + _dt.timedelta(seconds=t)
    local = utc_dt.astimezone(zi)
    offset = int(local.utcoffset().total_seconds())
    is_dst = local.dst() != _dt.timedelta(0)
    return offset, is_dst


def _probe_instants() -> list[int]:
    days = (
        (1600, 1, 1),
        (1700, 6, 15),
        (1800, 1, 1),
        (1900, 1, 1),
        (1945, 8, 15),
        (1969, 12, 31),
        (1970, 1, 1),
        (1980, 6, 15),
        (2000, 2, 29),
        (2023, 10, 29),
        (2026, 12, 22),
        (2038, 1, 19),
        (2050, 6, 15),
        (2099, 1, 15),
        (2099, 4, 1),
        (2099, 7, 1),
        (2099, 11, 1),
        (2100, 1, 1),
        (2100, 3, 15),
        (2100, 6, 15),
        (2100, 10, 15),
    )
    instants = []
    for y, m, d in days:
        base = _dt.date(y, m, d).toordinal() - _EPOCH_ORDINAL
        instants.append(base * 86400)
        instants.append(base * 86400 + 12 * 3600)
    instants.append(-1)
    instants.append(0)
    return instants


def verify_against_zoneinfo(table: ParsedTable) -> dict[str, int]:
    """Compare table semantics with Python zoneinfo (tzdata 2026b) everywhere."""
    import zoneinfo

    try:
        import tzdata  # type: ignore

        if tzdata.IANA_VERSION != TZDATA_VERSION:
            raise CheckError(
                f"Python tzdata package is {tzdata.IANA_VERSION}, "
                f"generator expects {TZDATA_VERSION}"
            )
    except ImportError:
        if not zoneinfo.TZPATH:
            raise CheckError(
                "no zoneinfo database: install the Python tzdata package "
                f"({TZDATA_VERSION}) for the generator self-check"
            )

    probes = _probe_instants()
    rule_years = (2026, 2038, 2099, 2100)
    checked_by_zone: dict[str, int] = {}
    total = 0

    def compare(zi, zone_name: str, zone: ParsedZone, t: int) -> None:
        nonlocal total
        off, dst, _ = eval_table_at(table, zone, t)
        zoff, zdst = _zoneinfo_state(zi, t)
        if (off, dst) != (zoff, zdst):
            raise CheckError(
                f"{zone_name} at {t}: table=({off}, dst={dst}) "
                f"zoneinfo=({zoff}, dst={zdst})"
            )
        total += 1
        checked_by_zone[zone_name] = checked_by_zone.get(zone_name, 0) + 1

    for zone in table.zones:
        name = zone.name
        try:
            zi = zoneinfo.ZoneInfo(name)
        except Exception as exc:  # noqa: BLE001 - report any zoneinfo failure
            raise CheckError(f"zoneinfo cannot load {name!r}: {exc}") from exc

        instants: list[int] = []
        for j in range(zone.transition_count):
            at_sec, _ = table.transitions[zone.transition_start + j]
            instants.extend((at_sec - 1, at_sec, at_sec + 1))
        instants.extend(probes)

        rule = table.futures[zone.future_rule_index]
        if rule.has_dst:
            for year in rule_years:
                for rule_part, offset in (
                    (rule.start, rule.std_offset),
                    (rule.end, rule.dst_offset),
                ):
                    boundary = _rule_instant_utc(year, rule_part, offset)
                    instants.extend(
                        (
                            boundary - 3600,
                            boundary - 1,
                            boundary,
                            boundary + 1,
                            boundary + 3600,
                        )
                    )

        for t in instants:
            if not (-62135596800 <= t <= 253402300799):
                continue  # outside datetime year 1..9999
            compare(zi, name, zone, t)

    # Explicit alias resolutions required by the spec.
    for alias, canonical in (
        ("Asia/Calcutta", "Asia/Kolkata"),
        ("UTC", "Etc/UTC"),
        ("GMT", "Etc/GMT"),
    ):
        zone = resolve_table_zone(table, alias)
        if zone is None or zone.name != canonical:
            raise CheckError(
                f"alias {alias!r} resolves to "
                f"{zone.name if zone else None!r}, expected {canonical!r}"
            )

    # CLDR territory-001 spot checks (aliases in CLDR resolve to canonical zones).
    windows_map = {key: table.zones[index].name for key, index in table.windows}
    for key, canonical in (
        ("UTC", "Etc/UTC"),
        ("India Standard Time", "Asia/Kolkata"),
        ("China Standard Time", "Asia/Shanghai"),
        ("Eastern Standard Time", "America/New_York"),
        ("GMT Standard Time", "Europe/London"),
        ("AUS Eastern Standard Time", "Australia/Sydney"),
        ("Pacific Standard Time", "America/Los_Angeles"),
    ):
        if windows_map.get(key) != canonical:
            raise CheckError(
                f"Windows key {key!r} maps to {windows_map.get(key)!r}, "
                f"expected {canonical!r}"
            )

    # Sample-zone report (must all have been checked).
    missing_samples = [name for name in SAMPLE_ZONES if name not in checked_by_zone]
    if missing_samples:
        raise CheckError(f"sample zones not checked: {missing_samples}")

    checked_by_zone["__total__"] = total
    for name in SAMPLE_ZONES:
        checked_by_zone[f"sample:{name}"] = checked_by_zone[name]
    return checked_by_zone


# ---------------------------------------------------------------------------
# Driver
# ---------------------------------------------------------------------------


def generate(zic_override: str | None = None) -> tuple[bytes, dict[str, object]]:
    (
        entries,
        _links,
        aliases,
        windows,
        dropped,
        zic_version,
    ) = build_model(zic_override)
    data = build_bytes(entries, aliases, windows, TZDATA_VERSION)
    table = verify_and_parse(data)
    counts = verify_against_zoneinfo(table)

    stats: dict[str, object] = {
        "tzdata_version": TZDATA_VERSION,
        "zic_version": zic_version,
        "zone_count": len(entries),
        "alias_count": len(aliases),
        "type_count": sum(len(entry.types) for entry in entries),
        "transition_count": sum(len(entry.transitions) for entry in entries),
        "future_rule_count": len(entries),
        "windows_count": len(windows),
        "windows_dropped": dropped,
        "bytes": len(data),
        "sha256": hashlib.sha256(data).hexdigest(),
        "checks": counts,
    }
    return data, stats


def format_summary(stats: dict[str, object]) -> str:
    checks = stats["checks"]
    assert isinstance(checks, dict)
    total = checks["__total__"]
    lines = [
        f"tzdata {stats['tzdata_version']} via {stats['zic_version']}",
        (
            f"zones {stats['zone_count']}  aliases {stats['alias_count']}  "
            f"types {stats['type_count']}  transitions {stats['transition_count']}  "
            f"future_rules {stats['future_rule_count']}  "
            f"windows {stats['windows_count']}"
            f" (dropped {len(stats['windows_dropped'])})"
        ),
        f"bytes {stats['bytes']}  sha256 {stats['sha256']}",
        f"self-check: {total} instants match Python zoneinfo (tzdata {TZDATA_VERSION})",
    ]
    sample_parts = []
    for name in SAMPLE_ZONES:
        sample_parts.append(f"{name}={checks[f'sample:{name}']}")
    lines.append("sample zones: " + ", ".join(sample_parts))
    dropped = stats["windows_dropped"]
    if dropped:
        lines.append(f"dropped Windows mappings: {dropped}")
    return "\n".join(lines)


def parse_args(argv: list[str] | None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Generate the MTZ1 timezone table for std.datetime.tz."
    )
    parser.add_argument(
        "--check",
        action="store_true",
        help="regenerate in memory and compare against the committed table",
    )
    parser.add_argument(
        "--write",
        action="store_true",
        help="write the table (default; explicit for spec compatibility)",
    )
    parser.add_argument(
        "--out",
        metavar="PATH",
        default=None,
        help=f"output path (default: {DEFAULT_OUTPUT})",
    )
    parser.add_argument(
        "--zic",
        metavar="PATH",
        default=None,
        help="zic binary to use (default: ZIC env, PATH, C:/msys64/usr/bin/zic.exe)",
    )
    args = parser.parse_args(argv)
    if args.check and args.write:
        parser.error("--check and --write are mutually exclusive")
    return args


def main(argv: list[str] | None = None) -> int:
    args = parse_args(argv)
    output = Path(args.out).resolve() if args.out else DEFAULT_OUTPUT

    try:
        data, stats = generate(args.zic)
    except (GenError, CheckError) as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 2

    print(format_summary(stats))

    if args.check:
        if not output.is_file():
            print(f"missing: {output}", file=sys.stderr)
            return 1
        existing = output.read_bytes()
        existing_sha = hashlib.sha256(existing).hexdigest()
        if existing != data:
            print(
                f"out of date: {output}\n"
                f"  committed: {len(existing)} bytes sha256 {existing_sha}\n"
                f"  generated: {len(data)} bytes sha256 {stats['sha256']}",
                file=sys.stderr,
            )
            return 1
        print(f"up to date: {output}")
        return 0

    output.parent.mkdir(parents=True, exist_ok=True)
    output.write_bytes(data)
    print(f"wrote {output}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
