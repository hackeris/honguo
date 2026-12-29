// SPDX-License-Identifier: GPL-3.0-or-later
#[path = "../gpu/spirv.rs"]
mod spirv;

use std::io::{Read, Write};

fn main() -> Result<(), String> {
    let mut bytes = Vec::new();
    std::io::stdin().read_to_end(&mut bytes).unwrap();
    if bytes.len() % 4 != 0 {
        return Err("incomplete word".into());
    }
    let input: Vec<_> = bytes
        .chunks_exact(4)
        .map(|b| u32::from_le_bytes(b.try_into().unwrap()))
        .collect();
    let result = spirv::lower(&input)?;
    let output: Vec<_> = result.iter().flat_map(|w| w.to_le_bytes()).collect();
    std::io::stdout().write_all(&output).unwrap();
    Ok(())
}

#[test]
fn validation() {
    for words in [
        &[][..],
        &[0x07230203, 0x10500, 0, 3, 0, 0],
        &[0x07230203, 0x10500, 0, 3, 0, 0x00020011, 12],
        &[0x07230203, 0x10500, 0, 3, 0, 0x00030011, 11],
    ] {
        assert!(spirv::lower(words).is_err());
    }
}
