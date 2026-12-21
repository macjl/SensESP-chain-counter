#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
set -euo pipefail

ui_dir=$(cd -- "$(dirname -- "$0")" && pwd)
build_dir=$(mktemp -d)
trap 'rm -rf -- "$build_dir"' EXIT

git -C "$ui_dir/../espos" archive HEAD ui | tar -x -C "$build_dir"
cp "$ui_dir/status.tsx" "$build_dir/ui/src/main.tsx"
npm --prefix "$build_dir/ui" ci
npm --prefix "$build_dir/ui" run build

bundle="$ui_dir/dist-gz"
mkdir -p "$bundle/assets"
rm -f -- "$bundle/assets/"*.gz
cp -R "$build_dir/components/espos_httpd/ui-dist/." "$bundle/"
