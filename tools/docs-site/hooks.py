"""MkDocs hooks for docs.openrts.dev.

docs/ has no English index of its own (docs/ru/README.md is the Russian
one), so the start page is made here from the documents' own first
headings: no second list to keep in step. Sections get readable names.
"""

import hashlib
import re
from pathlib import Path

from mkdocs.plugins import event_priority
from mkdocs.structure.files import File
from mkdocs.structure.nav import Section

CSS = Path(__file__).with_name("site.css")



def on_config(config):
    """site.css by a version mark from its contents: a browser that kept an
    old copy (the name never changes) fetches the new one after an edit."""
    mark = hashlib.sha256(CSS.read_bytes()).hexdigest()[:10]
    config.extra_css = [f"stylesheets/site.css?v={mark}"]
    return config


def _title(text, fallback):
    match = re.search(r"^#\s+(.+?)\s*$", text, re.M)
    return match.group(1) if match else fallback


def on_files(files, config):
    if files.get_file_from_path("index.md") or files.get_file_from_path("README.md"):
        return files
    english, reverse = [], []
    for f in files.documentation_pages():
        path = f.src_uri
        if path.startswith("ru/"):
            continue
        with open(f.abs_src_path, encoding="utf-8") as stream:
            title = _title(stream.read(), path)
        (reverse if path.startswith("reverse/") else english).append((title, path))
    lines = [
        "# Документация openRTS",
        "",
        "**[Русская документация →](ru/README.md)** — то же на русском,",
        "основной текст английский: при расхождении верен он.",
        "",
        "Сайт собирается из папки `docs/` репозитория при каждом изменении.",
        "",
        "## English",
        "",
    ]
    lines += [f"- [{t}]({p})" for t, p in sorted(english, key=lambda e: e[0].lower())]
    lines += ["", "## RTS reverse engineering", ""]
    lines += [f"- [{t}]({p})" for t, p in sorted(reverse, key=lambda e: e[0].lower())]
    files.append(File.generated(config, "index.md", content="\n".join(lines) + "\n"))
    files.append(File.generated(config, "stylesheets/site.css", abs_src_path=str(CSS)))
    return files


# The side menu's topics: (English name, Russian name, documents by file
# stem, in reading order). A document not listed goes to "Other".
TOPICS = [
    ("Overview", "Обзор", ["roadmap"]),
    ("Content and mods", "Контент и моды",
     ["vfs", "vfs-tutorial-ru", "assets", "pbr-materials", "inspector", "placements", "saves"]),
    ("Trains", "Поезда",
     ["train", "car-architecture", "train-systems", "train-owners", "pneumatics",
      "brakes-dll-replacement", "train-dll", "dll-vs-real", "train-displays", "savpe", "tape"]),
    ("Track, signals, traffic", "Путь, сигналы, движение",
     ["track", "paths", "signals", "signals-rts-vs-openrts", "native-signalling",
      "native-signalling-implementation", "traffic", "activities", "electrification", "cargo"]),
    ("World and graphics", "Мир и графика",
     ["world-objects", "grass", "weather", "sound", "shaders", "experimental-effects",
      "ray-tracing", "renderer-capabilities", "vr", "profiling"]),
    ("Multiplayer", "Сетевая игра",
     ["server", "net", "net-authority", "net-protocol-v2", "mp-event-2026-11-28"]),
    ("Editor and scripting", "Редактор и скрипты", ["editor", "scene", "scripting"]),
]
REVERSE_TOPICS = [
    ("How RTS is built", "Устройство RTS", ["runtime-overview"]),
    ("Trains and brakes", "Поезда и тормоза",
     ["rolling-stock", "brakes", "air-brakes-real", "brakes-dll", "train-dll",
      "legacy-dll-abi", "cab-screens", "car-menu", "walking"]),
    ("Track, signals, traffic", "Путь, сигналы, движение", ["track", "signals", "traffic", "cargo"]),
    ("World and graphics", "Мир и графика", ["ace", "shape-rendering", "shape-animation", "sky", "terrain"]),
    ("Multiplayer", "Сетевая игра", ["multiplayer", "multiplayer-protocol", "dispatcher"]),
]


def _stem(page):
    return page.file.src_uri.rsplit("/", 1)[-1][:-3]


def _group(items, topics, russian, parent):
    """Pages into topic sections; index pages first, unlisted ones in Other."""
    index = [i for i in items if i.is_page and _stem(i) in ("index", "README")]
    pages = [i for i in items if i.is_page and i not in index]
    sections = [i for i in items if i.is_section]
    result = list(index)
    placed = set()
    for english, ru, stems in topics:
        chosen = [p for stem in stems for p in pages if _stem(p) == stem]
        if chosen:
            result.append(Section(ru if russian else english, chosen))
            placed.update(id(p) for p in chosen)
    other = sorted((p for p in pages if id(p) not in placed), key=lambda p: (p.title or "").lower())
    if other:
        result.append(Section("Другое" if russian else "Other", other))
    result += sections
    for item in result:
        item.parent = parent
        if item.is_section:
            for child in item.children:
                if child.parent is None or child.is_page:
                    child.parent = item
    return result


def on_nav(nav, config, files):
    """Top tabs: the start page, English, Русский, RTS reverse engineering;
    in each, the side menu by topic."""
    home = [i for i in nav.items if i.is_page and i.file.src_uri == "index.md"]
    pages = [i for i in nav.items if i.is_page and i not in home]
    sections = {i.title.lower(): i for i in nav.items if i.is_section}

    english = Section("English", [])
    english.children = _group(pages, TOPICS, False, english)
    tabs = home + [english]

    ru = sections.get("ru")
    if ru:
        ru.title = "Русский"
        ru_reverse = [i for i in ru.children if i.is_section and i.title.lower() == "reverse"]
        for section in ru_reverse:
            section.title = "Разбор RTS"
            section.children = _group(section.children, REVERSE_TOPICS, True, section)
        ru.children = _group(ru.children, TOPICS, True, ru)
        ru.parent = None
        tabs.append(ru)

    reverse = sections.get("reverse")
    if reverse:
        reverse.title = "RTS reverse engineering"
        reverse.children = _group(reverse.children, REVERSE_TOPICS, False, reverse)
        reverse.parent = None
        tabs.append(reverse)

    nav.items = tabs
    # Previous / next links at a page's foot follow the new order.
    def walk(items):
        for item in items:
            if item.is_section:
                yield from walk(item.children)
            elif item.is_page:
                yield item
    nav.pages = list(walk(tabs))
    for before, page, after in zip([None] + nav.pages[:-1], nav.pages, nav.pages[1:] + [None]):
        page.previous_page, page.next_page = before, after
    return nav


@event_priority(-100)  # after the search plugin has written its index
def on_post_build(config):
    """The search index in plain UTF-8: the search plugin writes every
    Cyrillic letter as a 6-byte escape, not 2 bytes, and a 10 MB index failed
    to load in a browser, which stopped the rest of the theme's script
    (the side menu ran over the footer)."""
    import json
    index = Path(config.site_dir) / "search" / "search_index.json"
    if index.exists():
        data = json.loads(index.read_text(encoding="utf-8"))
        index.write_text(json.dumps(data, ensure_ascii=False, separators=(",", ":")), encoding="utf-8")
    # The language switch asks for /ru/sitemap.xml to keep the reader on the
    # same page; the one sitemap covers both languages.
    sitemap = Path(config.site_dir) / "sitemap.xml"
    if sitemap.exists():
        (Path(config.site_dir) / "ru" / "sitemap.xml").write_bytes(sitemap.read_bytes())
