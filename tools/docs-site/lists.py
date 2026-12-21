"""GitHub's lists for Python-Markdown.

The documents are written for GitHub (CommonMark): a list may follow its
paragraph's last line, and a nested item is indented to its parent's text,
2 or 3 spaces. Python-Markdown, MkDocs's parser, wants an empty line before
a list and 4 spaces a level, else the items run together into one
paragraph. `rewrite` finds the lists as CommonMark does and writes them out
as Python-Markdown reads them; the rest stays as it is.
"""

import re

from markdown_it import MarkdownIt

_PARSER = MarkdownIt("commonmark").enable("table")
_MARKER = re.compile(r"( {0,3})([-*+]|\d{1,9}[.)])( +|$)")


def _cut(line, width):
    """Without its first `width` spaces (fewer, if it has fewer)."""
    return line[min(width, len(line) - len(line.lstrip(" "))):]


def rewrite(text):
    lines = text.expandtabs(4).split("\n")
    depth = [0] * len(lines)      # list items the line is in
    indent = [0] * len(lines)     # where the innermost one's text begins
    marker = {}                   # the line an item begins on: its marker
    apart = set()                 # lines that need an empty one before them
    nested = []                   # the first lines of lists in items
    wrapped = set()               # the lines of paragraphs after their first

    open_items = []
    quoted = 0
    for token in _PARSER.parse("\n".join(lines)):
        if token.type in ("blockquote_open", "blockquote_close"):
            quoted += token.nesting
        elif quoted:
            continue  # the lines begin with ">": left alone
        elif token.type == "list_item_open":
            first, end = token.map
            base = open_items[-1] if open_items else 0
            found = _MARKER.match(_cut(lines[first], base)) if first not in marker else None
            if found is None:     # "- - item", an item in an item's first line
                open_items.append(base)
                continue
            spaces = len(found[3])
            width = base + len(found[1]) + len(found[2]) + (spaces if 1 <= spaces <= 4 else 1)
            open_items.append(width)
            marker[first] = found[2].replace(")", ".")
            for i in range(first, end):
                depth[i], indent[i] = len(open_items), width
        elif token.type == "list_item_close":
            open_items.pop()
        elif token.type == "paragraph_open":
            wrapped.update(range(token.map[0] + 1, token.map[1]))
        elif token.type in ("bullet_list_open", "ordered_list_open", "table_open"):
            first, end = token.map
            if not open_items or token.type == "table_open":
                apart.add(first)
            if not open_items:
                apart.add(end)
            elif token.type != "table_open":
                nested.append(first)

    # A list after an item's wrapped text: the text goes on one line (an
    # empty line would do too, but sets the item apart from its neighbours).
    joined = set()
    for first in nested:
        if first in marker and depth[first] > 1:
            i = first - 1
            while i not in marker and lines[i].strip() and depth[i] == depth[first] - 1:
                i -= 1
            text_lines = range(i + 1, first)
            if i in marker and depth[i] == depth[first] - 1 and not any(lines[j].endswith(("  ", "\\")) for j in range(i, first)):
                joined.update(text_lines)
            elif lines[first - 1].strip() and first - 1 not in marker:
                apart.add(first)

    # "... begins at" / "0. No code ..." is one sentence, not a numbered list.
    for i in wrapped:
        lines[i] = re.sub(r"^( *\d+)([.)] )", r"\1\\\2", lines[i])

    out = []
    block = 0  # the depth of the item the lines since the last empty one began with
    for i, line in enumerate(lines):
        if line.strip() and out and out[-1].strip():
            # An item after another's later paragraph or inner list, too.
            if i in apart or (i in marker and not 0 < block <= depth[i]):
                out.append("")
        if not out or not out[-1].strip():
            block = depth[i] if i in marker else 0
        if i in joined:
            out[-1] += " " + line.strip()
        elif i in marker:
            out.append("    " * (depth[i] - 1) + marker[i] + " " + line[indent[i]:].lstrip(" "))
        elif depth[i] and line.strip():
            out.append("    " * depth[i] + _cut(line, indent[i]))
        else:
            out.append(line)
    return "\n".join(out)
