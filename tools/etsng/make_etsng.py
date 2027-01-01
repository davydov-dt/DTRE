# The cargo classifier (ЕТСНГ) that is built into the programs, from its table (docs/cargo.md, "The ЕТСНГ codes").
#   python tools/etsng/make_etsng.py <table.txt> <the table's date, YYYY-MM-DD> [etsng/data/etsng.tsv]
# The table: UTF-8 text with tabs, as a spreadsheet saves it: in a row the group (or nothing: the one above), the code,
# the name; other cells (a report's date and time, its titles) are passed over. A spreadsheet takes the codes for
# numbers and loses the zeros before them: they are put back. Nothing is written of a table that does not read whole:
# a code twice, a wrong last figure (it checks the first five), a name without its group.

import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))


def control(code):
    """The sixth figure by the first five: their sum by the weights 1 to 5, else 3 to 7, over eleven."""
    figures = [int(c) for c in code[:5]]
    for first in (1, 3):
        rest = sum(f * (first + i) for i, f in enumerate(figures)) % 11
        if rest < 10:
            return rest
    return 0


def read(text):
    rows, errors, seen, group = [], [], {}, ''
    for number, line in enumerate(text.lstrip('\ufeff').splitlines(), 1):
        cells = [' '.join(cell.split()) for cell in line.split('\t')]
        at = next((i for i, cell in enumerate(cells) if re.fullmatch(r'\d{4,6}', cell)), None)
        if at is None:
            if any(cells):
                print(f'line {number} has no code, passed over: {" | ".join(c for c in cells if c)}')
            continue
        before = [c for c in cells[:at] if c and not re.fullmatch(r'[\d.:/ -]+', c)]
        name = next((c for c in cells[at + 1:] if c), '')
        group = before[-1] if before else group
        code = cells[at].zfill(6)
        if not name:
            errors.append(f'line {number}: {code} has no name')
        if not group:
            errors.append(f'line {number}: {code} has no group')
        if int(code[5]) != control(code):
            errors.append(f'line {number}: {code} is not a code (its last figure must be {control(code)})')
        if code in seen:
            errors.append(f'line {number}: {code} was in line {seen[code]}')
        seen[code] = number
        rows.append((group, code, name))
    return rows, errors


def main():
    if len(sys.argv) not in (3, 4) or not re.fullmatch(r'\d{4}-\d\d-\d\d', sys.argv[2]):
        sys.exit('python tools/etsng/make_etsng.py <table.txt> <YYYY-MM-DD> [etsng/data/etsng.tsv]')
    out = sys.argv[3] if len(sys.argv) == 4 else os.path.join(HERE, '..', '..', 'etsng', 'data', 'etsng.tsv')
    with open(sys.argv[1], encoding='utf-8') as f:
        rows, errors = read(f.read())
    if errors or not rows:
        sys.exit('\n'.join(errors[:50] + [f'{len(errors)} error(s), {len(rows)} code(s): nothing written']))
    groups = {}
    for group, code, name in rows:
        groups.setdefault(group, []).append((code, name))
    lines = ['# The ЕТСНГ cargo classifier. Made by tools/etsng/make_etsng.py: do not edit.', f'edition\t{sys.argv[2]}']
    for group, cargoes in groups.items():
        lines.append(f'group\t{group}')
        lines += [f'{code}\t{name}' for code, name in sorted(cargoes)]
    with open(out, 'w', encoding='utf-8', newline='\n') as f:
        f.write('\n'.join(lines) + '\n')
    print(f'{len(rows)} codes in {len(groups)} groups: {os.path.normpath(out)}')


main()
