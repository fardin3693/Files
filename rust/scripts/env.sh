#!/usr/bin/env bash
# Copyright (c) Files Community
# Licensed under the MIT License.
#
# Puts rustc/cargo on PATH for an interactive shell in the Arena sandbox.
# Cargo reads the linker flags from rust/.cargo/config.toml.
#
# Usage: source rust/scripts/env.sh

case ":$PATH:" in
  *":$HOME/.local/bin:"*) ;;
  *) export PATH="$HOME/.local/bin:$PATH" ;;
esac

if ! command -v cargo >/dev/null 2>&1; then
  echo 'rust env: cargo not found. Run rust/scripts/setup.sh first.' >&2
  return 1 2>/dev/null || exit 1
fi

echo "rust env: $(rustc --version) | $(cargo --version)"
