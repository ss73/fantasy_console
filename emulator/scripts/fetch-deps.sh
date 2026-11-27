#!/bin/sh
# Fetches the build dependencies into the project (nothing is installed
# system-wide): cc65 built from source into ../tools/cc65, the Lua 5.4
# sources into third_party/lua, and on macOS the SDL2 framework into
# third_party/. On Linux, install SDL2 with your package manager instead
# (e.g. apt install libsdl2-dev).
set -e
cd "$(dirname "$0")/.."
SDL_VERSION=2.30.9
LUA_VERSION=5.4.7
LUA_SHA256=9fbf5e28ef86c69858f6d3d34eccc32e911c1a28b4120ff3e84aaa70cfbf1e30

if [ ! -f third_party/lua/lua.h ]; then
    tmp=$(mktemp -d)
    curl -fsSL -o "$tmp/lua.tar.gz" "https://www.lua.org/ftp/lua-$LUA_VERSION.tar.gz"
    echo "$LUA_SHA256  $tmp/lua.tar.gz" | shasum -a 256 -c -
    tar xzf "$tmp/lua.tar.gz" -C "$tmp"
    mkdir -p third_party/lua
    cp "$tmp/lua-$LUA_VERSION"/src/*.c "$tmp/lua-$LUA_VERSION"/src/*.h "$tmp/lua-$LUA_VERSION"/README third_party/lua/
    rm -rf "$tmp"
fi

if [ ! -x ../tools/cc65/bin/ca65 ]; then
    mkdir -p ../tools
    [ -d ../tools/cc65 ] || git clone --depth 1 https://github.com/cc65/cc65.git ../tools/cc65
    make -C ../tools/cc65 -j8 bin
fi

if [ "$(uname)" = Darwin ] && [ ! -d third_party/SDL2.framework ]; then
    tmp=$(mktemp -d)
    curl -fsSL -o "$tmp/SDL2.dmg" \
        "https://github.com/libsdl-org/SDL/releases/download/release-$SDL_VERSION/SDL2-$SDL_VERSION.dmg"
    hdiutil attach -nobrowse -readonly -mountpoint "$tmp/mnt" "$tmp/SDL2.dmg" >/dev/null
    mkdir -p third_party
    cp -R "$tmp/mnt/SDL2.framework" third_party/
    hdiutil detach "$tmp/mnt" >/dev/null
    rm -rf "$tmp"
fi
echo "dependencies ready"
