"""Is every public name of the mods' API mentioned in the API pages?

sdk/mods/openrts.d.luau declares the API: its globals, its types and their
members. Each of those names must appear somewhere in docs/api/ (English)
and in docs/ru/api/ (Russian). The docs site's hook warns about the missing
ones, which fails `mkdocs build --strict`; run alone it prints them:

    python tools/docs-site/api_coverage.py

Operators (__add and the like) are left out: the pages give them as +, -.
"""

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
TYPES = ROOT / "sdk" / "mods" / "openrts.d.luau"
PAGES = {"en": ROOT / "docs" / "api", "ru": ROOT / "docs" / "ru" / "api"}

_DECLARE = re.compile(r"^declare\s+(?:class\s+|function\s+)?([A-Za-z_]\w*)")
_TYPE = re.compile(r"^(?:export\s+)?type\s+([A-Za-z_]\w*)")
_FIELD = re.compile(r"^\s+([A-Za-z_]\w*)\s*:")
_METHOD = re.compile(r"^\s+function\s+([A-Za-z_]\w*)\s*\(")
_WORD = re.compile(r"[A-Za-z_]\w*")


def public_names(text):
    """The names the types file makes public: declared globals and classes,
    type names, and the fields and methods inside their bodies."""
    names = set()
    for line in text.splitlines():
        line = line.split("--", 1)[0].rstrip()
        if not line:
            continue
        for pattern in (_DECLARE, _TYPE, _METHOD, _FIELD):
            match = pattern.match(line)
            if match:
                name = match.group(1)
                if not name.startswith("__"):
                    names.add(name)
                break
    return names


def mentioned(folder):
    """Every identifier written in the folder's pages."""
    words = set()
    for page in sorted(folder.rglob("*.md")):
        words.update(_WORD.findall(page.read_text(encoding="utf-8")))
    return words


def missing():
    """{language: sorted names not mentioned}; a language without pages is
    left out, as is the whole check when the types file is not there."""
    if not TYPES.exists():
        return {}
    names = public_names(TYPES.read_text(encoding="utf-8"))
    result = {}
    for language, folder in PAGES.items():
        if folder.is_dir():
            result[language] = sorted(names - mentioned(folder))
    return result


if __name__ == "__main__":
    gaps = missing()
    for language, names in gaps.items():
        if names:
            print(f"{PAGES[language].relative_to(ROOT)}: not mentioned: {', '.join(names)}")
    sys.exit(1 if any(gaps.values()) else 0)
