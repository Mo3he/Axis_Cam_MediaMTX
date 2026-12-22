#!/usr/bin/env python3
"""Makes app/html/settings.json, the list behind the All settings page, from the
sources of the bundled MediaMTX version, so no setting is typed in by hand:

    settings-schema.py <mediamtx source folder> <mediamtx.defaults.yml> <out.json>

- internal/conf/*.go     which settings there are, and their types
- api/openapi.yaml       the values a setting can have
- mediamtx.yml           sections, help text and defaults
- internal/core/conf_redact.go   which settings MediaMTX itself treats as secret

It stops with an error when a setting has a type it does not know, when the
sources disagree, or when the app would show a secret. A new MediaMTX version
then fails to build instead of getting a page with something missing.
"""
import json
import re
import sys
from pathlib import Path

import yaml

# Go types that are plain strings in the configuration but need their own field.
STRING_TYPES = {
    "string": "text",
    "Duration": "duration",
    "StringSize": "size",
    "HashableCredential": "text",
}

# The same rule as is_secret_key() in app/secrets.c, which hides the values.
SECRET = re.compile(r"(pass|password|passphrase|secret|token)$", re.I)

FIELD = re.compile(r'^\t(\w+)\s+(\S+)\s+`json:"([^",]+)[^"]*"([^`]*)`', re.M)


def fail(msg):
    sys.exit(f"settings-schema: {msg}")


def go_structs(folder):
    """{struct: {json name: (Go type, Go field name, deprecated)}}"""
    out = {}
    for file in sorted(folder.glob("*.go")):
        if file.name.endswith("_test.go"):
            continue
        for m in re.finditer(r"^type (\w+) struct \{\n(.*?)^\}", file.read_text(), re.M | re.S):
            fields = {f[2]: (f[1].lstrip("*"), f[0], "deprecated" in f[3]) for f in FIELD.findall(m[2]) if f[2] != "-"}
            if fields:
                out[m[1]] = fields
    return out


def go_choices(folder):
    """{type: values} of the string types that have constants for their values."""
    out = {}
    for file in sorted(folder.glob("*.go")):
        for name, value in re.findall(r'^\t\w+ +(\w+) += "([^"]*)"$', file.read_text(), re.M):
            out.setdefault(name, []).append(value)
    return out


class Schema:
    def __init__(self, src):
        self.choices = go_choices(src / "internal/conf")
        self.structs = go_structs(src / "internal/conf")
        self.api = yaml.safe_load((src / "api/openapi.yaml").read_text())["components"]["schemas"]

    def resolve(self, prop):
        for ref in [prop.get("$ref")] + [p.get("$ref") for p in prop.get("allOf", [])]:
            if ref:
                return self.resolve(self.api[ref.rsplit("/", 1)[1]])
        return prop

    def describe(self, where, prop, go_type):
        """The type of a setting, from its OpenAPI schema and its Go type."""
        prop = self.resolve(prop)
        kind = prop.get("type")
        if prop.get("enum"):
            return {"type": "choice", "choices": [str(v) for v in prop["enum"]]}
        if kind == "boolean":
            return {"type": "bool"}
        if kind == "integer":
            return {"type": "int", **({"min": 0} if go_type.startswith("uint") else {})}
        if kind == "number":
            return {"type": "number"}
        if kind == "string" and go_type in STRING_TYPES:
            return {"type": STRING_TYPES[go_type]}
        if kind == "string" and go_type in self.choices:
            return {"type": "choice", "choices": self.choices[go_type]}
        if kind == "array":
            item = self.resolve(prop["items"])
            if item.get("type") == "object":
                name = prop["items"].get("$ref", "").rsplit("/", 1)[-1]
                struct = go_type.removeprefix("[]")
                struct = {"Forward": "ForwardDest"}.get(struct, struct)
                return {"type": "list", "fields": self.fields(where, item, struct or name)}
            of = self.describe(where, item, go_type.removeprefix("[]") if go_type.startswith("[]") else "string")
            return {"type": "choices", "choices": of["choices"]} if of["type"] == "choice" else {"type": "list", "item": of["type"]}
        fail(f"{where}: no field for type {go_type} ({kind})")

    def fields(self, where, schema, struct, skip=()):
        go, api = self.structs.get(struct), schema.get("properties", {})
        if not go:
            fail(f"{where}: no Go struct {struct}")
        if set(go) - set(skip) != set(api) - set(skip):
            fail(f"{where}: {struct} and the OpenAPI file differ: {sorted(set(go) ^ set(api))}")
        out = []
        for name, (go_type, _, deprecated) in go.items():
            if name in skip:
                continue
            field = {"name": name, **self.describe(f"{where}.{name}", api[name], go_type)}
            if deprecated:
                field["deprecated"] = True
            if SECRET.search(name):
                field["secret"] = True
            out.append(field)
        return out


def comment_text(line):
    return re.sub(r"^[\s#]*#\s?", "", line).rstrip()


def read_help(text):
    """[(scope, section, name, help, {field: help})] in the order of mediamtx.yml."""
    found, section, pending, last, inner = [], "", [], "", None
    scope, lines = "global", text.splitlines()
    for i, line in enumerate(lines):
        if re.match(r"\s*#{20,}$", line):
            title = re.match(r"\s*# (.+)", lines[i + 1]) if i + 1 < len(lines) else None
            section, pending, last = (title[1].split("->")[-1].strip() if title else section), [], ""
            continue
        if i and re.match(r"\s*#{20,}$", lines[i - 1]):
            continue  # the title itself
        indent = 0 if scope == "global" else 2
        key = re.match(r"^( *)(\w+):", line)
        if line.startswith("pathDefaults:"):
            scope, pending = "path", []
        elif line.startswith("paths:"):
            break
        elif not line.strip():
            pending, last = [], ""
        elif key and len(key[1]) == indent:
            # Keys that follow each other share the comment above the first one.
            last = "\n".join(pending) if pending else last
            inner = {}
            found.append((scope, section, key[2], last, inner))
            pending = []
        elif len(line) - len(line.lstrip()) > indent and inner is not None:
            # Inside a list: the comments there explain the fields of an entry.
            field = re.match(r"^(?:- )?(\w+):(?: |$)", comment_text(line).strip())
            if field and not re.match(r"^\s*#\s*\*", line):
                if pending:
                    inner.setdefault(field[1], "\n".join(pending))
                pending = []
            elif line.lstrip().startswith("#"):
                pending.append(comment_text(line))
        elif line.lstrip().startswith("#"):
            pending.append(comment_text(line))
    return found


def as_default(setting, value, where):
    """The default as the page has it; a value that does not fit the type is an error."""
    kind = setting["type"]
    if kind in ("list", "choices"):
        value = value or []
        if "fields" in setting:
            by_name = {f["name"]: f for f in setting["fields"]}
            value = [{k: as_default(by_name[k], v, f"{where}.{k}") for k, v in item.items()} for item in value]
    elif value is None:
        value = ""
    elif kind in ("text", "duration", "size", "choice") and not isinstance(value, bool):
        value = str(value)
    fits = {
        "bool": lambda: isinstance(value, bool),
        "int": lambda: isinstance(value, int) and not isinstance(value, bool),
        "number": lambda: isinstance(value, (int, float)) and not isinstance(value, bool),
        "choice": lambda: value in setting["choices"],
        "choices": lambda: set(value) <= set(setting["choices"]),
        "list": lambda: isinstance(value, list),
    }.get(kind, lambda: isinstance(value, str))
    if not fits():
        fail(f"{where}: the default {value!r} does not fit the type {kind}")
    return value


def secret_check(src, structs):
    """Everything MediaMTX hides in its own API must be hidden here too."""
    text = (src / "internal/core/conf_redact.go").read_text()
    names = {go: name for fields in structs.values() for name, (_, go, _) in fields.items()}
    hidden = set(re.findall(r"= redactSecret(?:String|Credential)\([^()]*\.(\w+)\)", text))
    if not hidden:
        fail("found no secrets in conf_redact.go")
    for go in sorted(hidden - {"User", "Pass"}):  # of a URL: hidden by their place in it
        if go not in names:
            fail(f"conf_redact.go hides {go}, which is not a setting")
        # A user name is shown: it tells the entries of a list apart.
        if not SECRET.search(names[go]) and names[go] != "username":
            fail(f"{names[go]} is a secret for MediaMTX: add it to SECRET here and to is_secret_key() in app/secrets.c")


def build(src, app_defaults):
    schema = Schema(src)
    secret_check(src, schema.structs)
    settings = {
        "global": schema.fields("global", schema.api["GlobalConf"], "Conf", ("pathDefaults", "paths")),
        "path": schema.fields("path", schema.api["PathConf"], "Path", ("name",)),
    }
    text = (src / "mediamtx.yml").read_text()
    upstream, app = yaml.safe_load(text), yaml.safe_load(app_defaults.read_text())
    defaults = {"global": (upstream, app), "path": (upstream["pathDefaults"], app.get("pathDefaults") or {})}
    by_name = {scope: {s["name"]: s for s in items} for scope, items in settings.items()}

    sections = []
    for scope, title, name, text, inner in read_help(text):
        setting = by_name[scope].pop(name, None)
        if not setting:
            fail(f"mediamtx.yml has {name}, which is not a setting")
        if not sections or (sections[-1]["scope"], sections[-1]["title"]) != (scope, title):
            sections.append({"scope": scope, "title": title, "settings": []})
        setting["help"] = text
        setting["default"] = as_default(setting, defaults[scope][0][name], name)
        if name in defaults[scope][1]:
            ours = as_default(setting, defaults[scope][1][name], name)
            if ours != setting["default"]:
                setting["appDefault"] = ours
        for field in setting.get("fields", []):
            if field["name"] in inner:
                field["help"] = inner[field["name"]]
        sections[-1]["settings"].append(setting)
    for scope, rest in by_name.items():
        for title, old in (("Other", False), ("Deprecated", True)):
            items = [s for s in rest.values() if s.get("deprecated", False) == old]
            for setting in items:
                setting.setdefault("help", "")
                if not old:
                    print(f"settings-schema: warning: {setting['name']} is not in mediamtx.yml", file=sys.stderr)
            if items:
                sections.append({"scope": scope, "title": title, "settings": items})
    return sections


def main():
    if len(sys.argv) != 4:
        sys.exit(__doc__)
    src, app_defaults, out = map(Path, sys.argv[1:])
    sections = build(src, app_defaults)
    out.write_text(json.dumps({"sections": sections}, separators=(",", ":"), ensure_ascii=False) + "\n")
    print(f"{out}: {sum(len(s['settings']) for s in sections)} settings in {len(sections)} sections")


if __name__ == "__main__":
    main()
