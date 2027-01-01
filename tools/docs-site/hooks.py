"""MkDocs hooks for docs.openrts.dev.

The site is sorted by reader, not by subsystem. English lives in docs/,
its Russian copy in docs/ru/ (the same names); each language has its own
tabs by audience:

    players/   Players / Игрокам: how to get, start and play openRTS,
               in plain language (written in Russian first)
    plain/     In plain words / Простыми словами: the big features for
               non-programmers, each page ending with its technical one
    api/       Scripting API / API скриптинга: the Luau API of mods
    the rest   Technical / Техническое: the documents at docs/ and
               docs/ru/, grouped by topic (TOPICS)
    reverse/   RTS reverse engineering / Разбор RTS (REVERSE_TOPICS)

Every page is drawn with its own language's menu (on_page_context), so a
Russian reader sees Russian tabs only. The start page (docs/index.md) has
the Russian menu. The English technical index (tech/index.md) is made
here from the documents' own first headings: no second list to keep in
step; the Russian one is docs/ru/README.md.
"""

import hashlib
import logging
import re
import sys
from pathlib import Path

from mkdocs.plugins import event_priority
from mkdocs.structure.files import File
from mkdocs.structure.nav import Navigation, Section

sys.path.insert(0, str(Path(__file__).parent))
import api_coverage  # noqa: E402
from lists import rewrite  # noqa: E402

# Under "mkdocs", so `mkdocs build --strict` counts these warnings.
log = logging.getLogger("mkdocs.hooks.openrts")

CSS = Path(__file__).with_name("site.css")
TECH_INDEX = "tech/index.md"  # made here, English

# The audience tabs before Technical: (folder, English name, Russian name,
# the folder's pages in reading order). An entry is a page's file stem or a
# group (English name, Russian name, stems). The folder's index.md comes
# first; a page not listed goes last, by title.
AUDIENCES = [
    ("players", "Players", "Игрокам",
     ["get-rts", "install", "start-menu", "in-game", "controls", "differences",
      "network", "own-server", "dispatchers", "problems"]),
    ("plain", "In plain words", "Простыми словами",
     ["brakes", "signals", "graphics", "mods", "editor", "map-signalling"]),
    ("api", "Scripting API", "API скриптинга",
     [("Start", "Начало", ["first-mod", "mod-files", "lifecycle"]),
      ("Modules", "Модули",
       ["globals", "util", "time", "events-commands", "vector-location", "world",
        "components", "trains", "track", "players", "net", "storage", "ui", "render",
        "shaders", "sound", "input", "train-plugins", "display-scripts"]),
      ("Types and limits", "Типы и ограничения", ["types", "limits"]),
      ("Examples", "Примеры", ["examples"])]),
]

# Technical's side menu by topic: (English name, Russian name, documents by
# file stem, in reading order). A document not listed goes to "Other".
TOPICS = [
    ("Overview", "Обзор", ["roadmap", "research-leads"]),
    ("Content and mods", "Контент и моды",
     ["vfs", "vfs-tutorial-ru", "assets", "pbr-materials", "inspector", "placements", "saves"]),
    ("Trains", "Поезда",
     ["train", "car-architecture", "train-systems", "train-owners", "pneumatics",
      "brakes-dll-replacement", "train-dll", "dll-vs-real", "train-displays", "savpe", "tape"]),
    ("Track, signals, traffic", "Путь, сигналы, движение",
     ["track", "paths", "signals", "signals-rts-vs-openrts", "native-signalling",
      "native-signalling-implementation", "signalling-file", "signalling-recordings", "traffic", "activities",
      "electrification", "cargo", "passengers"]),
    ("World and graphics", "Мир и графика",
     ["world-objects", "grass", "vegetation", "animation", "weather", "sound", "shaders", "experimental-effects",
      "ray-tracing", "renderer-capabilities", "vr", "benchmark", "profiling"]),
    ("Multiplayer", "Сетевая игра",
     ["server", "net", "net-authority", "net-protocol-v2", "mp-event-2026-11-28"]),
    ("Editor, scripts and mods", "Редактор, скрипты и моды",
     ["editor", "consist-editor", "car-editor", "scene", "graphs", "graph-editor", "scripting", "mods-api"]),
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
TECHNICAL = ("Technical", "Техническое")
REVERSE = ("RTS reverse engineering", "Разбор RTS")

_NAVS = {}  # "ru" / "en": the language's menu, made in on_nav


def on_page_markdown(markdown, page, config, files):
    """The lists as GitHub reads them (lists.py)."""
    return rewrite(markdown)


def on_config(config):
    """site.css by a version mark from its contents: a browser that kept an
    old copy (the name never changes) fetches the new one after an edit."""
    mark = hashlib.sha256(CSS.read_bytes()).hexdigest()[:10]
    config.extra_css = [f"stylesheets/site.css?v={mark}"]
    return config


def _title(text, fallback):
    match = re.search(r"^#\s+(.+?)\s*$", text, re.M)
    return match.group(1) if match else fallback


def _file_title(path, fallback):
    with open(path, encoding="utf-8") as stream:
        return _title(stream.read(), fallback)


def _russian(uri):
    """Russian: docs/ru/, the start page, and a Russian original kept in
    docs/ (vfs-tutorial-ru.md)."""
    return uri.startswith("ru/") or uri == "index.md" or uri.endswith("-ru.md")


def _in_language(uri):
    """The path inside its language's folder: ru/players/x.md -> players/x.md."""
    return uri[3:] if uri.startswith("ru/") else uri


def _stem(uri):
    return uri.rsplit("/", 1)[-1][:-3]


def on_files(files, config):
    """The English technical index, from the documents' first headings,
    grouped as the side menu is. Also warns about names of the mods' API
    (sdk/mods/openrts.d.luau) that the API pages do not mention."""
    for language, names in api_coverage.missing().items():
        if names:
            folder = "docs/api" if language == "en" else "docs/ru/api"
            log.warning(f"{folder} does not mention these names of sdk/mods/openrts.d.luau: "
                        + ", ".join(names))
    if not files.get_file_from_path(TECH_INDEX):
        english = {}
        for f in files.documentation_pages():
            uri = f.src_uri
            if "/" in uri or _russian(uri):
                continue
            english[_stem(uri)] = (_file_title(f.abs_src_path, uri), uri)
        lines = [
            "# Technical documentation",
            "",
            "How openRTS is built: its subsystems, formats, network and plans,",
            "for developers and content authors. Players start at",
            "[Players](../players/index.md); the big features in a few words are in",
            "[In plain words](../plain/index.md); the mods' Luau API is in",
            "[Scripting API](../api/index.md).",
            "",
            "The documents are written in English; their Russian copies are",
            "[here](../ru/README.md). Where the two differ, the English text is right.",
        ]
        placed = set()
        for name, _, stems in TOPICS:
            chosen = [english[s] for s in stems if s in english]
            if chosen:
                lines += ["", f"## {name}", ""]
                lines += [f"- [{t}](../{u})" for t, u in chosen]
                placed.update(u for _, u in chosen)
        other = sorted((e for e in english.values() if e[1] not in placed), key=lambda e: e[0].lower())
        if other:
            lines += ["", "## Other", ""] + [f"- [{t}](../{u})" for t, u in other]
        files.append(File.generated(config, TECH_INDEX, content="\n".join(lines) + "\n"))
    files.append(File.generated(config, "stylesheets/site.css", abs_src_path=str(CSS)))
    return files


def _walk(items):
    for item in items:
        if item.is_section:
            yield from _walk(item.children)
        elif item.is_page:
            yield item


def _adopt(section):
    """Parents for a section's children, down the tree."""
    for child in section.children:
        child.parent = section
        if child.is_section:
            _adopt(child)
    return section


def _tab(title, pages, order, russian, index=None, flat_other=False):
    """A tab: its index page first, then the pages and groups of `order`;
    the pages it does not list last (in an "Other" group if `flat_other`
    is off)."""
    by_stem = {_stem(p.file.src_uri): p for p in pages}
    children = [index] if index else []
    placed = set()
    for entry in order:
        if isinstance(entry, str):
            if entry in by_stem:
                children.append(by_stem[entry])
                placed.add(entry)
            continue
        english, ru, stems = entry
        chosen = [by_stem[s] for s in stems if s in by_stem]
        placed.update(s for s in stems if s in by_stem)
        if chosen:
            children.append(Section(ru if russian else english, chosen))
    rest = sorted((p for s, p in by_stem.items() if s not in placed),
                  key=lambda p: _file_title(p.file.abs_src_path, p.file.src_uri).lower())
    if rest:
        if flat_other:
            children += rest
        else:
            children.append(Section("Другое" if russian else "Other", rest))
    section = _adopt(Section(title, children))
    section.parent = None
    return section


def on_nav(nav, config, files):
    """Two menus, Russian and English, each with the tabs by audience; the
    pages' previous / next links follow their own language's order."""
    pages = {p.file.src_uri: p for p in _walk(nav.items)}
    home = pages.get("index.md")
    navs = {}
    for lang in ("ru", "en"):
        russian = lang == "ru"
        mine = {_in_language(u): p for u, p in pages.items() if _russian(u) == russian and p is not home}
        tabs = []
        taken = set()
        for folder, english, ru, order in AUDIENCES:
            inside = {u: p for u, p in mine.items() if u.startswith(folder + "/")}
            index = inside.pop(f"{folder}/index.md", None)
            taken.update(inside)
            if index or inside:
                taken.add(f"{folder}/index.md")
                tabs.append(_tab(ru if russian else english, list(inside.values()), order, russian,
                                 index, flat_other=folder != "api"))
        reverse = {u: p for u, p in mine.items() if u.startswith("reverse/")}
        taken.update(reverse)
        index_uri = "README.md" if russian else TECH_INDEX
        tech_index = mine.get(index_uri)
        taken.add(index_uri)
        technical = [p for u, p in mine.items() if u not in taken]
        tabs.append(_tab(TECHNICAL[russian], technical, TOPICS, russian, tech_index))
        if reverse:
            tabs.append(_tab(REVERSE[russian], list(reverse.values()), REVERSE_TOPICS, russian))
        menu = Navigation(tabs, list(_walk(tabs)))
        menu.homepage = home
        navs[lang] = menu
    _NAVS.clear()
    _NAVS.update(navs)

    # Previous / next links at a page's foot: inside its language; the start
    # page leads to the Russian players' pages.
    for menu in navs.values():
        order = menu.pages
        for before, page, after in zip([None] + order[:-1], order, order[1:] + [None]):
            page.previous_page, page.next_page = before, after
    if home:
        home.parent = None
        home.previous_page = None
        home.next_page = navs["ru"].pages[0] if navs["ru"].pages else None
    everything = navs["ru"].pages + navs["en"].pages + ([home] if home else [])
    combined = Navigation(navs["ru"].items, everything)
    combined.homepage = home
    return combined


def on_page_context(context, page, config, nav):
    """The page's own language's menu."""
    menu = _NAVS.get("ru" if _russian(page.file.src_uri) else "en")
    if menu is not None:
        context["nav"] = menu
    return context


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
