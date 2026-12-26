#!/usr/bin/env python3
"""Check direct core includes and tokens without expanding macros or resolving aliases.

This lexical scan sees inactive branches and cannot follow indirect calls.
"""

from __future__ import annotations

import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parents[1]
SCAN_DIRS = ("src", "include")
VALID_SUFFIXES = {".c", ".cc", ".cpp", ".h", ".hpp"}

FORBIDDEN_CALLS = {
    name: re.compile(rf"\b{name}\s*\(")
    for name in ("millis", "micros", "delay", "delayMicroseconds", "yield",
                 "malloc", "calloc", "realloc")
}
FORBIDDEN_USAGE = {
    **FORBIDDEN_CALLS,
    "String": re.compile(r"\bString\b"),
    "Serial": re.compile(r"\bSerial\b"),
    "TwoWire": re.compile(r"\bTwoWire\b"),
    "new": re.compile(r"\bnew\b"),
    "std::vector": re.compile(r"\bstd\s*::\s*vector\b"),
    "std::string": re.compile(r"\bstd\s*::\s*string\b"),
}

# A parenthesized name can suppress a function-like macro, e.g. (std::malloc)(n).
# A control statement's opening parenthesis belongs to the condition.
GROUPED_CALL_RE = re.compile(
    r"(?P<control>\b(?:if|while|switch)\s*)?"
    r"(?P<opens>(?:\(\s*)+)(?:::\s*)?(?:std\s*::\s*)?"
    r"(?P<name>\w+)(?P<closes>(?:\s*\))+)\s*(?=\()"
)
INCLUDE_PREFIX_RE = re.compile(r"\s*(?:#|%:)\s*include\s*")
HEADER_RE = re.compile(r'<([^>\n]+)>|"([^"\n]+)"')
RAW_STRING_START_RE = re.compile(
    r'(?:u8|u|U|L)?R"(?P<delimiter>[^ ()\\\t\r\n]{0,16})\('
)
QUOTED_LITERAL_START_RE = re.compile(r'''(?:u8|u|U|L)?(?P<quote>["'])''')
NUMBER_START_RE = re.compile(r"(?:[0-9]|\.[0-9])(?:[eEpP][+-]|[\w.]|'(?=\w))*")


def _blank_non_code(text: str) -> str:
    return "".join("\n" if char == "\n" else " " for char in text)


def _quoted_literal_end(text: str, start: int, quote: str) -> int:
    cursor = start + 1
    while cursor < len(text):
        if text[cursor] == "\\":
            cursor = min(cursor + 2, len(text))
        elif text[cursor] == quote:
            return cursor + 1
        else:
            cursor += 1
    return len(text)


def strip_non_code(text: str, headers: list[str] | None = None) -> str:
    """Mask comments, literals and direct headers without evaluating directives."""
    # Phase-2 line splicing joins identifiers and comment delimiters. Remember
    # the joins: a raw-string terminator may not be manufactured by a splice,
    # because C++ preserves physical backslash/newline pairs inside raw bodies.
    parts = re.split(r"\\\r?\n", text)
    splice_positions: set[int] = set()
    length = 0
    for part in parts[:-1]:
        length += len(part)
        splice_positions.add(length)
    text = "".join(parts)
    output: list[str] = []
    line_start = 0
    cursor = 0
    while cursor < len(text):
        if text.startswith("//", cursor):
            end = text.find("\n", cursor + 2)
            if end < 0:
                end = len(text)
            output.append(_blank_non_code(text[cursor:end]))
            cursor = end
            continue
        if text.startswith("/*", cursor):
            end = text.find("*/", cursor + 2)
            end = len(text) if end < 0 else end + 2
            output.append(_blank_non_code(text[cursor:end]))
            cursor = end
            continue

        # Inspect the logical directive after splicing and masking comments.
        # Capture quoted operands before literal masking, and keep header names
        # such as <new> out of the token checks.
        if text[cursor] in '<"' and INCLUDE_PREFIX_RE.fullmatch(
            "".join(output[line_start:])
        ):
            header = HEADER_RE.match(text, cursor)
            if header:
                if headers is not None:
                    headers.append(header.group(1) or header.group(2))
                output.append(_blank_non_code(header.group()))
                cursor = header.end()
                continue

        raw = RAW_STRING_START_RE.match(text, cursor)
        at_token_start = cursor == 0 or not (
            text[cursor - 1].isalnum() or text[cursor - 1] == "_"
        )
        if raw is not None and at_token_start:
            terminator = ")" + raw.group("delimiter") + '"'
            end = text.find(terminator, raw.end())
            while end >= 0 and any(
                end < position < end + len(terminator)
                for position in splice_positions
            ):
                end = text.find(terminator, end + 1)
            end = len(text) if end < 0 else end + len(terminator)
            output.append(_blank_non_code(text[cursor:end]))
            cursor = end
            continue

        # Consume preprocessing numbers before recognizing apostrophes. A
        # character literal can directly follow a keyword (return'(';), so
        # the previous character alone cannot distinguish it from a separator.
        number = NUMBER_START_RE.match(text, cursor) if at_token_start else None
        if number is not None:
            output.append(number.group())
            cursor = number.end()
            continue

        literal = QUOTED_LITERAL_START_RE.match(text, cursor)
        if literal is not None:
            end = _quoted_literal_end(text, literal.end() - 1,
                                      literal.group("quote"))
            output.append(_blank_non_code(text[cursor:end]))
            cursor = end
            continue

        output.append(text[cursor])
        if text[cursor] == "\n":
            line_start = len(output)
        cursor += 1
    return "".join(output)


def verify_strip_non_code() -> None:
    adversarial = (
        'const char* line = "// hidden"; millis();\n'
        '/* unmatched quote \" */ micros();\n'
        'const char* raw = R"tag(/* delayMicroseconds() */)tag"; yield();\n'
        '// millis(); "\n'
    )
    code = strip_non_code(adversarial)
    for call_name in ("millis", "micros", "yield"):
        if len(FORBIDDEN_CALLS[call_name].findall(code)) != 1:
            raise RuntimeError(f"strip_non_code self-test failed for {call_name}")
    if FORBIDDEN_CALLS["delayMicroseconds"].search(code) is not None:
        raise RuntimeError("strip_non_code raw-string self-test failed")

    separated = strip_non_code(
        "static const unsigned fast = 400'000;\n"
        "void separated() { millis(); }\n"
        "static const unsigned slow = 100'000;\n"
    )
    if len(FORBIDDEN_CALLS["millis"].findall(separated)) != 1:
        raise RuntimeError("strip_non_code digit-separator self-test failed")

    balanced = strip_non_code(
        "static const unsigned clock = 1'000'000;\n"
        "void balanced() { millis(); }\n"
    )
    if len(FORBIDDEN_CALLS["millis"].findall(balanced)) != 1:
        raise RuntimeError("strip_non_code balanced digit-separator self-test failed")

    for prefix in ("", "L", "u", "U", "u8"):
        literals = strip_non_code(
            f"auto open = {prefix}'('; millis(); auto close = {prefix}')';\n"
            f'auto text = {prefix}"/* micros() */";\n'
        )
        if len(FORBIDDEN_CALLS["millis"].findall(literals)) != 1:
            raise RuntimeError(f"strip_non_code {prefix!r} character-literal self-test failed")
        if FORBIDDEN_CALLS["micros"].search(literals) is not None:
            raise RuntimeError(f"strip_non_code {prefix!r} string-literal self-test failed")

    adjacent = strip_non_code(
        "char open() { return'('; }\n"
        "void adjacent() { millis(); auto close = ')'; }\n"
    )
    if len(FORBIDDEN_CALLS["millis"].findall(adjacent)) != 1:
        raise RuntimeError("strip_non_code keyword-adjacent character self-test failed")

    for number in ("400'000", "1'000'000", "0xAB'CD", "0b10'01", "1.25",
                   ".5", "1e+1'0", "0x1.fp+1'0"):
        code = strip_non_code(f"auto value = {number}; millis(); auto close = ')';")
        if len(FORBIDDEN_CALLS["millis"].findall(code)) != 1:
            raise RuntimeError(f"strip_non_code number {number!r} self-test failed")

    for name, pattern in FORBIDDEN_CALLS.items():
        spliced = strip_non_code(name[:2] + "\\\n" + name[2:] + "();")
        if len(pattern.findall(spliced)) != 1:
            raise RuntimeError(f"strip_non_code spliced {name} self-test failed")
        hidden = strip_non_code(
            f'// continued comment \\\n{name}();\n'
            f'/\\\n* {name}(); */\n'
            f'auto raw = R"tag()ta\\\ng"; {name}();)tag";\n'
            f'auto text = "{name}()";\n'
        )
        if pattern.search(hidden) is not None:
            raise RuntimeError(f"strip_non_code hidden {name} self-test failed")


def find_violations(text: str) -> dict[str, int]:
    headers: list[str] = []
    code = strip_non_code(text.removeprefix("\ufeff"), headers)
    violations: dict[str, int] = {}
    for name, pattern in FORBIDDEN_USAGE.items():
        count = len(pattern.findall(code))
        if count:
            violations[name] = count
    for call in GROUPED_CALL_RE.finditer(code):
        name = call["name"]
        opens = call["opens"].count("(") - bool(call["control"])
        if name in FORBIDDEN_CALLS and opens >= call["closes"].count(")"):
            violations[name] = violations.get(name, 0) + 1
    for header in headers:
        path = pathlib.PurePosixPath(header.replace("\\", "/")).as_posix()
        if path in ("Arduino.h", "Wire.h") or path.startswith(("driver/", "freertos/")):
            rule = f"#include {header}"
            violations[rule] = violations.get(rule, 0) + 1
    return violations


def verify_guard() -> None:
    for header in ("Arduino.h", "Wire.h", "driver/i2c_master.h", "freertos/task.h"):
        for operand in (f'"{header}"', f"<{header}>"):
            for prefix in ("#include ", "%:include ", "\ufeff#include",
                           " /* x */ # /**/ inc\\\nlude\t/**/ "):
                if find_violations(prefix + operand) != {f"#include {header}": 1}:
                    raise RuntimeError(f"guard missed include {prefix + operand!r}")

    positive = {
        "millis": "auto ms = millis();",
        "micros": "auto us = micros();",
        "delay": "delay(1);",
        "delayMicroseconds": "delayMicroseconds(2);",
        "yield": "yield();",
        "String": "String text;",
        "Serial": 'auto text = "String"; Serial.println();',
        "TwoWire": "Two\\\nWire wire;",
        "new": "auto p = new int[4];",
        "malloc": "auto p = std::malloc /* bytes */ (8);",
        "calloc": "auto p = calloc(4, 2);",
        "realloc": "p = ::realloc(p, 16);",
        "std::vector": "std /* gap */ :: vector<int> v;",
        "std::string": "std::str\\\ning s;",
    }
    for rule, snippet in positive.items():
        if find_violations(snippet) != {rule: 1}:
            raise RuntimeError(f"guard missed {rule} in {snippet!r}")

    for name in FORBIDDEN_CALLS:
        for callee in (name, f"::{name}", f"std::{name}", f"(::std::{name})"):
            if find_violations(f"({callee}) /* call */ (4);") != {name: 1}:
                raise RuntimeError(f"guard missed parenthesized call to {callee}")

    for header in ("./Wire.h", "./driver/i2c_master.h", r"freertos\task.h"):
        if find_violations(f'#include "{header}"') != {f"#include {header}": 1}:
            raise RuntimeError(f"guard missed include {header!r}")

    allowed = (
        '#include <new>\n#include "driver_tools.h"\n'
        'void f() = delete; std::string_view view; int newValue;\n'
        'MyString s; SerialPort port; TwoWires w; my_malloc(4);\n'
        'auto allocator = (std::malloc); (my_calloc)(1, 2);\n'
        'if (malloc) (void)inspect();\n'
        '/** String new malloc(4)\n#include <Arduino.h>\n */\n'
        '// continued \\\n#include "Wire.h"\n'
        'auto s = "new String" u8"std::string";\n'
        'auto t = LR"tag(Serial\n#include <driver/i2c_master.h>\n)tag";\n'
    )
    violations = find_violations(allowed)
    if violations:
        raise RuntimeError(f"guard false positives: {violations}")


def collect_sources() -> list[pathlib.Path]:
    files: list[pathlib.Path] = []
    for dirname in SCAN_DIRS:
        root = ROOT / dirname
        if not root.exists():
            continue
        for path in root.rglob("*"):
            if path.is_file() and path.suffix.lower() in VALID_SUFFIXES:
                files.append(path)
    return files


def main() -> int:
    verify_strip_non_code()
    verify_guard()
    errors: list[str] = []
    for path in collect_sources():
        raw = path.read_text(encoding="utf-8", errors="replace")
        violations = find_violations(raw)
        if violations:
            rel = path.relative_to(ROOT).as_posix()
            errors.append(f"forbidden core usage in {rel}: {violations}")

    if errors:
        print("Core timing guard FAILED:")
        for err in errors:
            print(f"- {err}")
        return 1

    print("Core timing guard PASSED")
    return 0


if __name__ == "__main__":
    sys.exit(main())
