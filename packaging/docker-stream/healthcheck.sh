#!/usr/bin/env bash
# Healthy when the compositor and Sunshine are running and Sunshine's web UI answers (any HTTP status).
pgrep -x sway >/dev/null || exit 1
pgrep -x sunshine >/dev/null || exit 1
code="$(curl -ks -o /dev/null -w '%{http_code}' --max-time 5 https://127.0.0.1:47990/)"
[ "$code" != "000" ] || exit 1
