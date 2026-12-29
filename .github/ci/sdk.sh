#!/usr/bin/env bash
# Extract the pinned linux/amd64 SDK without running the image.
set -euo pipefail
image=devkitpro/devkitarm@sha256:15b79ce75822c289538d8153da5fa7aafe5e6adc32ad8a575a197beca0f0761b
docker pull --platform linux/amd64 "$image"
cid=$(docker create --platform linux/amd64 "$image" /bin/true)
trap 'docker rm -v "$cid" >/dev/null' EXIT
sdk="$RUNNER_TEMP/devkitpro"
docker cp "$cid:/opt/devkitpro" "$sdk"
echo "DEVKITPRO=$sdk" >> "$GITHUB_ENV"
echo "DEVKITARM=$sdk/devkitARM" >> "$GITHUB_ENV"
printf '%s\n' "$sdk/devkitARM/bin" "$sdk/tools/bin" >> "$GITHUB_PATH"
