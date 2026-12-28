#!/bin/sh
set -eu
test "$("$1" --version)" = '42sh (development)'
