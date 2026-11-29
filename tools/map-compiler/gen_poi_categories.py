#!/usr/bin/env python3
# -*- coding: utf-8 -*-

"""
Таблица категорий простого поиска (меню SEARCH) для прошивки.

Единственные источники:
  * features.csv, колонка SearchCategory - категория каждого POI-кода (128..191);
    "-" - код в поиск не входит (препятствия, 152);
  * poi_categories.csv - порядок категорий в меню и их названия "RU / EN".
Маска кодов категории выводится из features.csv, вручную её нигде не пишут.

Результат - src/core/map/poi_categories_gen.h (лежит в репозитории, чтобы сборка прошивки не
требовала Python). Запуск без параметров перезаписывает файл, с --check только сверяет
(CI и tests/test_poi_categories.py): правка CSV без перегенерации заголовка ломает проверку.

    python3 tools/map-compiler/gen_poi_categories.py [--check]
"""

import argparse
import csv
import os
import sys
from typing import Dict, List, Tuple

POI_CODE_FIRST = 128
POI_CODE_LAST = 191
EXCLUDED = "-"
TITLE_MAX_CHARS = 2 * 27 + 3   # "RU / EN": на экране 176 px не больше 27 символов 5x7 + запас

HERE = os.path.dirname(os.path.abspath(__file__))
DEFAULT_FEATURES = os.path.join(HERE, "features.csv")
DEFAULT_CATEGORIES = os.path.join(HERE, "poi_categories.csv")
DEFAULT_OUTPUT = os.path.join(HERE, "..", "..", "src", "core", "map", "poi_categories_gen.h")


class CategoryError(ValueError):
    pass


def load_categories(path: str) -> List[Tuple[str, str]]:
    """[(id, title)] в порядке файла."""
    result: List[Tuple[str, str]] = []
    seen = set()
    with open(path, encoding="utf-8", newline="") as f:
        reader = csv.reader(f, delimiter=";")
        header = next(reader, None)
        if header is None or [h.strip() for h in header[:2]] != ["Category", "Title"]:
            raise CategoryError(f"{path}: ожидается заголовок 'Category;Title'")
        for n, row in enumerate(reader, start=2):
            if not row or not "".join(row).strip():
                continue
            if len(row) != 2:
                raise CategoryError(f"{path}:{n}: ожидаются 2 колонки")
            cid, title = row[0].strip(), row[1].strip()
            if not cid or not title:
                raise CategoryError(f"{path}:{n}: пустой id или название")
            if cid == EXCLUDED or cid in seen:
                raise CategoryError(f"{path}:{n}: недопустимый или повторный id '{cid}'")
            if len(title) > TITLE_MAX_CHARS:
                raise CategoryError(f"{path}:{n}: название длиннее {TITLE_MAX_CHARS} символов")
            seen.add(cid)
            result.append((cid, title))
    if not result:
        raise CategoryError(f"{path}: нет категорий")
    return result


def load_code_categories(path: str) -> Dict[int, str]:
    """{POI-код: id категории или '-'} по колонке SearchCategory; все строки кода должны совпадать."""
    codes: Dict[int, str] = {}
    with open(path, encoding="utf-8", newline="") as f:
        reader = csv.reader(f, delimiter=";")
        header = next(reader, None) or []
        names = [h.strip() for h in header]
        if "SearchCategory" not in names or "Layer" not in names:
            raise CategoryError(f"{path}: нет колонки SearchCategory или Layer")
        i_cat = names.index("SearchCategory")
        i_layer = names.index("Layer")
        for n, row in enumerate(reader, start=2):
            if len(row) < 8:
                continue
            try:
                code = int(row[0].strip())
            except ValueError:
                continue
            layer = row[i_layer].strip()
            cat = row[i_cat].strip() if len(row) > i_cat else ""
            if layer != "pois":
                if cat:
                    raise CategoryError(f"{path}:{n}: SearchCategory задана у кода {code} вне слоя pois")
                continue
            if not (POI_CODE_FIRST <= code <= POI_CODE_LAST):
                raise CategoryError(f"{path}:{n}: POI-код {code} вне {POI_CODE_FIRST}..{POI_CODE_LAST}")
            if not cat:
                raise CategoryError(f"{path}:{n}: у POI-кода {code} не задана SearchCategory "
                                    f"(категория или '{EXCLUDED}')")
            if codes.setdefault(code, cat) != cat:
                raise CategoryError(f"{path}:{n}: код {code} в категориях '{codes[code]}' и '{cat}'")
    return codes


def build_masks(categories: List[Tuple[str, str]], codes: Dict[int, str]) -> List[Tuple[str, int, List[int]]]:
    ids = {cid for cid, _ in categories}
    members: Dict[str, List[int]] = {cid: [] for cid in ids}
    for code in sorted(codes):
        cat = codes[code]
        if cat == EXCLUDED:
            continue
        if cat not in ids:
            raise CategoryError(f"код {code}: категории '{cat}' нет в poi_categories.csv")
        members[cat].append(code)
    result = []
    for cid, title in categories:
        if not members[cid]:
            raise CategoryError(f"категория '{cid}' не содержит ни одного кода в features.csv")
        mask = 0
        for code in members[cid]:
            mask |= 1 << (code - POI_CODE_FIRST)
        result.append((title, mask, members[cid]))
    return result


def render(rows: List[Tuple[str, int, List[int]]]) -> str:
    out = [
        "/* Сгенерировано tools/map-compiler/gen_poi_categories.py - не править вручную.",
        " * Источники: tools/map-compiler/features.csv (колонка SearchCategory) и",
        " * tools/map-compiler/poi_categories.csv (порядок и названия). Бит маски = код Type - 128. */",
        "#ifndef PURRGO_POI_CATEGORIES_GEN_H",
        "#define PURRGO_POI_CATEGORIES_GEN_H",
        "",
        "static const poi_category_t k_categories[] = {",
    ]
    for title, mask, members in rows:
        out.append(f'    {{ "{title}", 0x{mask:016X}ULL }},   /* ' + " ".join(map(str, members)) + " */")
    out += ["};", "", "#endif /* PURRGO_POI_CATEGORIES_GEN_H */", ""]
    return "\n".join(out)


def generate(features: str = DEFAULT_FEATURES, categories: str = DEFAULT_CATEGORIES) -> str:
    return render(build_masks(load_categories(categories), load_code_categories(features)))


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--features", default=DEFAULT_FEATURES)
    ap.add_argument("--categories", default=DEFAULT_CATEGORIES)
    ap.add_argument("--output", default=DEFAULT_OUTPUT)
    ap.add_argument("--check", action="store_true", help="только сверить файл с источниками")
    args = ap.parse_args()

    try:
        text = generate(args.features, args.categories)
    except (CategoryError, OSError) as e:
        print(f"gen_poi_categories: {e}", file=sys.stderr)
        return 1

    out = os.path.normpath(args.output)
    if args.check:
        try:
            with open(out, encoding="utf-8", newline="") as f:
                current = f.read()
        except OSError:
            current = None
        if current != text:
            print(f"gen_poi_categories: {out} устарел, запустите "
                  f"python3 tools/map-compiler/gen_poi_categories.py", file=sys.stderr)
            return 1
        return 0

    with open(out, "w", encoding="utf-8", newline="") as f:
        f.write(text)
    print(f"gen_poi_categories: записан {out}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
