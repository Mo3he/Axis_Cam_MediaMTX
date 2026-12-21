"""Tests of ci/settings-schema.py on small sources in MediaMTX's own layout: the
build must stop when the All settings page would miss something or show a secret."""
import json
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
FILES = {
    "internal/conf/conf.go": '''package conf
type Conf struct {
\tLogLevel LogLevel `json:"logLevel"`
\tHLSSegmentDuration Duration `json:"hlsSegmentDuration"`
\tUsers []User `json:"users"`
\tOld *string `json:"old,omitempty" deprecated:"true"`
}
type User struct {
\tPass Credential `json:"pass"`
}
''',
    "internal/conf/path.go": '''package conf
type Path struct {
\tName string `json:"name"`
\tRecord bool `json:"record"`
\tMaxReaders int `json:"maxReaders"`
\tPassphrase string `json:"srtReadPassphrase"`
}
''',
    "internal/core/conf_redact.go": "p.Passphrase = redactSecretString(p.Passphrase)\n",
    "api/openapi.yaml": '''components:
  schemas:
    GlobalConf:
      properties:
        logLevel: {type: string, enum: [error, info]}
        hlsSegmentDuration: {type: string}
        users: {type: array, items: {$ref: '#/components/schemas/User'}}
        old: {type: string}
    User: {type: object, properties: {pass: {type: string}}}
    PathConf:
      properties:
        name: {type: string}
        record: {type: boolean}
        maxReaders: {type: integer}
        srtReadPassphrase: {type: string}
''',
    "mediamtx.yml": '''###############################################
# Global settings -> General

# Verbosity.
logLevel: info
# Length.
hlsSegmentDuration: 1s
# People.
users:
  # Their password.
- pass:

###############################################
# Default path settings

pathDefaults:

  ###############################################
  # Default path settings -> Record

  # Save it.
  record: no
  maxReaders: 0
  srtReadPassphrase:

paths:
  all_others:
''',
    "app.yml": "logLevel: error\n",
}


def run(**changes):
    """changes: file name with _ for the dots and slashes, (old, new)"""
    with tempfile.TemporaryDirectory() as tmp:
        for name, text in FILES.items():
            change = changes.pop(name.rsplit("/", 1)[-1].split(".")[0], None)
            if change:
                assert change[0] in text, change
                text = text.replace(*change)
            file = Path(tmp, name)
            file.parent.mkdir(parents=True, exist_ok=True)
            file.write_text(text)
        assert not changes
        out = Path(tmp, "out.json")
        r = subprocess.run([sys.executable, ROOT / "ci/settings-schema.py", tmp, f"{tmp}/app.yml", out],
                           capture_output=True, text=True, check=False)
        return r, json.loads(out.read_text()) if out.exists() else None


def refused(reason, **changes):
    r, out = run(**changes)
    assert r.returncode and out is None and reason in r.stderr, f"{changes}: {r.stderr or r.stdout}"


FILES = {k: v.replace(" Credential ", " HashableCredential ").replace(" LogLevel `", " LogLevel `") for k, v in FILES.items()}
r, schema = run()
assert r.returncode == 0, r.stderr
found = {s["name"]: {**s, "section": sec["title"], "scope": sec["scope"]} for sec in schema["sections"] for s in sec["settings"]}
assert set(found) == {"logLevel", "hlsSegmentDuration", "users", "old", "record", "maxReaders", "srtReadPassphrase"}
assert (found["logLevel"]["type"], found["logLevel"]["choices"], found["logLevel"]["default"], found["logLevel"]["appDefault"]) == \
    ("choice", ["error", "info"], "info", "error")
assert found["hlsSegmentDuration"]["type"] == "duration" and found["hlsSegmentDuration"]["help"] == "Length."
assert found["users"]["fields"][0]["secret"] and found["srtReadPassphrase"]["secret"]
assert found["old"]["deprecated"] and found["old"]["section"] == "Deprecated"
assert (found["record"]["type"], found["record"]["scope"], found["record"]["section"]) == ("bool", "path", "Record")

# A new version brings a type, a setting or a secret that nobody has looked at.
refused("no field for type NewType", conf=("Duration `", "NewType `"))
refused("differ", path=("\tMaxReaders", '\tExtra int `json:"extra"`\n\tMaxReaders'))
refused("differ", openapi=("        maxReaders: {type: integer}\n", ""))
refused("does not fit", mediamtx=("maxReaders: 0", "maxReaders: many"))
refused("which is not a setting", mediamtx=("  maxReaders: 0", "  maxReaders: 0\n  typo: 1"))
refused("is a secret for MediaMTX", conf_redact=("p.Passphrase = redactSecretString(p.Passphrase)",
                                                 "p.MaxReaders = redactSecretString(p.MaxReaders)"))
print("settings schema: all checks passed")
