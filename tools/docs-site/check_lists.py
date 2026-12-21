"""Are the site's lists, tables and code the ones GitHub shows?

    python tools/docs-site/check_lists.py        (from the repository's root)

Every document is rendered as the site does it (lists.py, then
Python-Markdown with mkdocs.yml's extensions) and as CommonMark; the items
with their depth and text, the tables and the code blocks must agree.
"""

import re
import sys
from html.parser import HTMLParser
from pathlib import Path

import markdown
from markdown_it import MarkdownIt

sys.path.insert(0, str(Path(__file__).parent))
from lists import rewrite  # noqa: E402
from mkdocs.config import load_config  # noqa: E402


class Shape(HTMLParser):
    """(depth, the item's own text) of each item, the tables and code blocks."""

    def __init__(self, html):
        super().__init__()
        self.items, self.open, self.tables, self.code, self.pre = [], [], 0, 0, 0
        self.feed(html)
        self.items = [(d, re.sub(r"\W+", "", "".join(t))) for d, t in self.items]

    def handle_starttag(self, tag, attrs):
        if tag == "li":
            self.items.append((len(self.open) + 1, []))
            self.open.append(self.items[-1][1])
        elif tag == "table" and ("class", "highlighttable") not in attrs:
            self.tables += 1
        elif tag == "pre":
            self.code += 1
            self.pre += 1

    def handle_endtag(self, tag):
        if tag == "li" and self.open:
            self.open.pop()
        elif tag == "pre":
            self.pre -= 1

    def handle_data(self, data):
        if self.open and not self.pre:
            self.open[-1].append(data)


def main():
    config = load_config("mkdocs.yml")
    github = MarkdownIt("commonmark").enable("table")
    wrong = items = 0
    files = sorted(Path("docs").rglob("*.md"))
    for path in files:
        text = path.read_text(encoding="utf-8")
        site = markdown.Markdown(extensions=config.markdown_extensions, extension_configs=config.mdx_configs)
        ours, theirs = Shape(site.convert(rewrite(text))), Shape(github.render(text))
        items += len(theirs.items)
        if ours.items != theirs.items:
            wrong += 1
            at = next((i for i, (a, b) in enumerate(zip(ours.items, theirs.items)) if a != b), -1)
            print(f"{path}: {len(ours.items)} items, GitHub {len(theirs.items)}")
            if at >= 0:
                print(f"    here {ours.items[at][0]} {ours.items[at][1][:90]!r}\n    GitHub {theirs.items[at][0]} {theirs.items[at][1][:90]!r}")
        if (ours.tables, ours.code) != (theirs.tables, theirs.code):
            wrong += 1
            print(f"{path}: tables, code {ours.tables}, {ours.code}; GitHub {theirs.tables}, {theirs.code}")
    print(f"{len(files)} documents, {items} items, {wrong} differences")
    return 1 if wrong else 0


if __name__ == "__main__":
    sys.exit(main())
