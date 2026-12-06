"""jobs.DEFAULTS/CHOICES/RANGES → cpp/src/settings.h·app/src/schema.json (설정 한 곳에서만 고치기).
실행: ../.venv/bin/python gen_settings.py [--check]   --check = 안 쓰고 생성물이 최신인지만 봄(다르면 종료 코드 1)
settings.h 에는 화면이 손잡이를 만들 설정 표(JSON, vn_settings_schema)도 같이 들어감.
schema.json 은 `vn-render schema` 출력과 같은 글(흉내 화면이 읽음)."""
import json
import os
import sys

from jobs import CHOICES, DEFAULTS, RANGES

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
OUT = os.path.join(ROOT, "cpp", "src", "settings.h")
SCHEMA_OUT = os.path.join(ROOT, "app", "src", "schema.json")


def camel(name):
    return "".join(w[:1].upper() + w[1:] for w in name.split("_"))


def is_choice(key, val):
    return isinstance(val, str) and key in CHOICES


def field(key, val):
    if is_choice(key, val):   # 고르는 설정 = enum class(이름 = 설정 이름 CamelCase, 값 = 고를 것 CamelCase)
        return camel(key), f"{camel(key)}::{camel(val)}"
    if isinstance(val, bool):
        return "bool", "true" if val else "false"
    if isinstance(val, int):
        return "int", str(val)
    if isinstance(val, float):
        return "double", repr(val)
    if isinstance(val, str):
        return "std::string", f'"{val}"'
    if isinstance(val, list) and len(val) == 3:
        return "Triple", "(Triple{" + ", ".join(repr(float(v)) for v in val) + "})"   # 괄호: 매크로 인자 안 쉼표
    raise TypeError(f"{key}: 모르는 형 {type(val)}")


# validate 안 손으로 쓴 규칙(아래 text 끝 두 줄)을 화면에도 알림
RULES = {"window": "odd", "chroma_window": "zero_or_odd"}


def schema():
    keys = []
    for k, v in DEFAULTS.items():
        row = {"key": k, "type": field(k, v)[0], "default": v}
        row["type"] = "choice" if is_choice(k, v) else {"double": "float", "std::string": "text", "Triple": "triple"}.get(
            row["type"], row["type"])
        if k in CHOICES:
            row["choices"] = sorted(CHOICES[k])
        if k in RANGES:
            row["min"], row["max"] = RANGES[k]
        if k in RULES:
            row["rule"] = RULES[k]
        keys.append(row)
    return json.dumps({"version": 1, "keys": keys}, separators=(",", ":"))


def enums():
    """고르는 설정마다 enum class + 글 ↔ 값(choiceName·parseChoice, 모르는 글은 오류)"""
    out = []
    for k, opts in CHOICES.items():
        if not is_choice(k, DEFAULTS[k]):
            continue
        t, names = camel(k), sorted(opts)
        listed = ", ".join(f"'{o}'" for o in names)
        out.append(f"enum class {t} {{ " + ", ".join(camel(o) for o in names) + " };\n"
                   f"inline const char* choiceName({t} v) {{\n  switch (v) {{\n"
                   + "".join(f'    case {t}::{camel(o)}: return "{o}";\n' for o in names)
                   + f'  }}\n  return "";\n}}\n'
                   f"inline void parseChoice(const std::string& t, {t}& v) {{\n"
                   + "".join(f'  if (t == "{o}") {{\n    v = {t}::{camel(o)};\n    return;\n  }}\n' for o in names)
                   + f'  throw std::invalid_argument(std::string(tr("{k}는 [{listed}] 중 하나여야 합니다: ", "{k} must be one of [{listed}]: ")) + t);\n}}\n')
    return "\n".join(out)


def validate_body():
    """validate() 안 RANGES 검사 줄(고르는 설정은 parseChoice 가 이미 막음)"""
    checks = []
    for k, (lo, hi) in RANGES.items():
        if isinstance(DEFAULTS[k], list):   # by_size: 세 값 각각
            checks.append(f"  for (double v : s.{k})\n    if (!(v >= {lo!r} && v <= {hi!r}))\n"
                          f'      throw std::invalid_argument(std::string(tr("{k}는 {lo}~{hi} 사이여야 합니다: ", "{k} must be between {lo} and {hi}: ")) + std::to_string(v));')
            continue
        checks.append(f"  if (!(s.{k} >= {lo!r} && s.{k} <= {hi!r}))\n"
                      f'    throw std::invalid_argument(std::string(tr("{k}는 {lo}~{hi} 사이여야 합니다: ", "{k} must be between {lo} and {hi}: ")) + std::to_string(s.{k}));')
    return "\n".join(checks)


def header():
    rows = [f"  X({t}, {k}, {d})" for k, (t, d) in ((k, field(k, v)) for k, v in DEFAULTS.items())]
    fields, body = " \\\n".join(rows), validate_body()
    return f"""// 생성됨: lab/gen_settings.py 가 lab/jobs.py DEFAULTS·CHOICES·RANGES 에서 만듦. 손으로 고치지 말 것.
#pragma once
#include <array>
#include <stdexcept>
#include <string>

#include "lang.h"

namespace vn {{

using Triple = std::array<double, 3>;

{enums()}
// X(형, 이름, 기본값)
#define VN_SETTINGS_FIELDS(X) \\
{fields}

struct Settings {{
#define VN_FIELD(T, name, def) T name = def;
  VN_SETTINGS_FIELDS(VN_FIELD)
#undef VN_FIELD
}};

inline void validate(const Settings& s) {{
{body}
  if (s.window % 2 == 0) throw std::invalid_argument(tr("겹칠 장 수는 홀수여야 합니다(가운데 장 기준)", "Frames to stack must be odd (centered on the current frame)"));
  if (s.chroma_window && s.chroma_window % 2 == 0) throw std::invalid_argument(tr("색 겹칠 장 수는 0 이거나 홀수여야 합니다", "Color frames to stack must be 0 or odd"));
}}

// 화면용 설정 표: key·type(bool/int/float/choice/triple)·default·min·max·choices·rule(odd/zero_or_odd)
inline const char* settingsSchema() {{
  return R"VNJSON({schema()})VNJSON";
}}

}}  // namespace vn
"""


def main(check):
    stale = []
    for path, text in ((OUT, header()), (SCHEMA_OUT, schema() + "\n")):   # schema.json 끝 줄바꿈 = println!
        try:
            with open(path, encoding="utf-8") as f:
                same = f.read() == text
        except FileNotFoundError:
            same = False
        if check:
            if not same:
                stale.append(path)
            continue
        with open(path, "w", encoding="utf-8") as f:
            f.write(text)
        print(f"{path}: 설정 {len(DEFAULTS)}개")
    if stale:
        print("생성물이 jobs.py 와 다름 — gen_settings.py 를 돌릴 것:\n  " + "\n  ".join(stale))
        return 1
    if check:
        print("생성물 최신")
    return 0


if __name__ == "__main__":
    sys.exit(main("--check" in sys.argv[1:]))
