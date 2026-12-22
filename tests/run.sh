#!/usr/bin/env sh
# Unit tests for the MP4/box parsing and request helpers in config.c, run with
# Address/UB sanitizers against a stub FastCGI header, and a check that every
# commented example in the bundled defaults still parses when uncommented, and
# tests for the login check in the configuration editor, the All settings page
# (its list, its editor for mediamtx.yml, hiding secrets) and the time arithmetic
# of the Recordings page.
# Run by CI (ci.yml, build.yml) and by acap-build.sh before every release.
set -eu
cd "$(dirname "$0")/.."
cc=${CC:-cc}
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
"$cc" -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined \
	-Itests/fcgi_stub tests/test_mp4.c app/cameras.c app/secrets.c -o "$out/test_mp4"
"$out/test_mp4"
"$cc" -D_GNU_SOURCE -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined \
	tests/test_cameras.c app/cameras.c -o "$out/test_cameras"
"$out/test_cameras"
"$cc" -D_GNU_SOURCE -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined \
	tests/test_secrets.c app/secrets.c -o "$out/test_secrets"
"$out/test_secrets"
"$cc" -D_GNU_SOURCE -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined \
	tests/test_recorder.c app/recorder.c -lpthread -o "$out/test_recorder"
"$out/test_recorder"
ruby tests/test_defaults.rb
node tests/test_logins.js
node tests/test_yml.js
node tests/test_kept.js
node tests/test_configured.js
for tz in Europe/Stockholm America/New_York Asia/Kolkata UTC; do
	TZ=$tz node tests/test_footage.js
done
# The Docker build always runs this one too.
if python3 -c 'import yaml' 2>/dev/null; then
	python3 tests/test_settings_schema.py
else
	echo "settings schema: not run here, PyYAML is missing (the Docker build runs it)"
fi
