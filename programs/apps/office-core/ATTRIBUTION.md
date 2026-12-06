# Attribution

`office-core-nova` is a port of the `office-core` crate from:

- **Upstream project**: rust-office — https://github.com/rsasaki0109/rust-office
- **Author**: rsasaki0109 and rust-office contributors
- **License**: MIT OR Apache-2.0 (NovaOS uses the MIT option; see `LICENSE`)

## What was ported

| Upstream file | Ported to | Changes |
|---------------|-----------|---------|
| `crates/office-core/src/style.rs` | `src/style.rs` | Removed serde; `String` → fixed-capacity `RunText<N>` |
| `crates/office-core/src/selection.rs` | `src/selection.rs` | Removed serde |
| `crates/office-core/src/document.rs` | `src/document.rs` | `Vec` → fixed arrays; removed base64/serde/std::path; kept tree model and helpers |
| `crates/office-core/src/editor.rs` | `src/editor.rs` | `Vec<Snapshot>` → fixed-depth arrays; kept public method names and undo/redo semantics |

## Why the changes

NovaOS is a freestanding x86-64 kernel with no standard library, no allocator-backed
`Vec`/`String` in user programs, and no serde. The port keeps the upstream document
model and editing semantics but uses fixed-capacity, allocation-free data structures
so it can compile as `no_std` and link into a PE32+ app.

Public type and method names are preserved so the code remains recognizably
rust-office. Formatting decisions (named styles, A4 page defaults, 12pt body text,
undo/redo behavior) are inherited from upstream.
