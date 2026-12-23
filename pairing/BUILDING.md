# Building the Relay pairing library

Use Rust 1.100.0 (Cargo and rustc) on x86-64 Linux. Install the
`aarch64-unknown-linux-gnu` standard library as well for Steam Frame.
With rustup, run these commands in this directory:

```
rustup toolchain install 1.100.0 --profile minimal
rustup target add --toolchain 1.100.0 aarch64-unknown-linux-gnu
cargo fetch --locked
```

The desktop build uses Cargo automatically. The player needs libcurl
with WebSockets and the OpenSSL backend, plus OpenSSL 3 or later.
The release builder mounts the toolchain in the offline SDK and builds
the static library there for the selected target. For a rebuild from
the matching source archive, set `VIDEOFRAMEVR_PAIRING_VENDOR` to the
absolute path of its `relay-crates` directory before running the builder.
