#!/usr/bin/env python3

import argparse
import re
from pathlib import Path


API_PATTERN = re.compile(
    r"AXAPI_SYM\(([^,]+),\s*([A-Za-z_][A-Za-z0-9_]*),\s*(\(.*\))\)"
)


def read_api_definitions(path: Path) -> list[tuple[str, str, str]]:
    definitions = []
    for line in path.read_text(encoding="ascii").splitlines():
        match = API_PATTERN.fullmatch(line.strip())
        if match:
            definitions.append(
                (match.group(1).strip(), match.group(2), match.group(3))
            )
    if not definitions:
        raise ValueError(f"no API definitions found in {path}")
    return definitions


def write_import(output_dir: Path, return_type: str, name: str, args: str) -> None:
    source = f"""#include <aurix/axapi.h>

{return_type} (*{name}) {args} = 0;

__attribute__((section(".axapi.imports"), used))
static struct axapi_import __axapi_import_{name} = {{
\t"{name}", (uintptr_t *)&{name}
}};
"""
    path = output_dir / f"{name}.c"
    if not path.exists() or path.read_text(encoding="ascii") != source:
        path.write_text(source, encoding="ascii", newline="\n")


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("definitions", type=Path)
    parser.add_argument("output_dir", type=Path, nargs="?")
    parser.add_argument("--list", action="store_true")
    args = parser.parse_args()

    definitions = read_api_definitions(args.definitions)
    if args.list:
        print(" ".join(name for _, name, _ in definitions))
        return
    if args.output_dir is None:
        parser.error("output_dir is required unless --list is used")

    args.output_dir.mkdir(parents=True, exist_ok=True)
    for return_type, name, parameters in definitions:
        write_import(args.output_dir, return_type, name, parameters)


if __name__ == "__main__":
    main()
