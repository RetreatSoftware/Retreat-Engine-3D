# Rust goldens (E4)

`float_text.json` (`[bits_hex, text]`) and `parse_cases.json` (`{text, written|error}`) were written by the frozen
Rust build's serde_json 1.0.154 (the version in the engine's `Cargo.lock`, floats by zmij 1.0.23) with
`make_goldens.rs.txt` (a throwaway `main.rs`; build it in a scratch crate with `serde_json = "=1.0.154"`).
Never edited by hand; `.gitattributes` keeps their bytes.
