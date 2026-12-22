#!/bin/zsh
# Build the two sides of the IPC protocol together, without repackaging Wine.
set -eu
cd ${0:A:h}/..
if [[ -x build/local-rust/bin/cargo ]];then
  export PATH="$PWD/build/local-rust/bin:$PATH"
fi
if [[ -f build/local-cargo/config.toml ]];then
  export CARGO_HOME="$PWD/build/local-cargo"
fi
command -v cargo >/dev/null || { echo 'Rust with cargo is required' >&2; exit 1; }
cargo build --release --locked
make -C native/metal-runtime ../../build/metal-runtime/libbs_metal.a
make -C native/sr-runtime
make -C native/wlan-runtime
make -C native/engine
make -C wine-dlls/cudart64_12 ../../build/wine-dlls/x86_64-unix/cudart64_12.so
