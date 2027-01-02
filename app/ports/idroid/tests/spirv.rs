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

#[cfg(test)]
mod tests {
    use super::spirv;
    use std::collections::{BTreeMap, BTreeSet};

    fn push(out: &mut Vec<u32>, op: u32, args: &[u32]) {
        out.push(((args.len() as u32 + 1) << 16) | op);
        out.extend_from_slice(args);
    }

    fn verify_module(words: &[u32], expect_no_switch: bool) {
        assert!(words.len() >= 5 && words[0] == 0x07230203);
        let bound = words[3];
        let mut pos = 5;
        let mut insts = Vec::new();
        while pos < words.len() {
            let wc = (words[pos] >> 16) as usize;
            let op = words[pos] & 0xffff;
            assert!(wc >= 1 && pos + wc <= words.len());
            insts.push((op, words[pos + 1..pos + wc].to_vec()));
            pos += wc;
        }
        if expect_no_switch {
            assert_eq!(insts.iter().filter(|(op, _)| *op == 251).count(), 0, "OpSwitch remains");
        }
        // If `spirv-val` is available in PATH, validate strictly under Vulkan 1.2.
        if let Ok(mut child) = std::process::Command::new("spirv-val")
            .args(["--target-env", "vulkan1.2", "-"])
            .stdin(std::process::Stdio::piped())
            .stdout(std::process::Stdio::piped())
            .stderr(std::process::Stdio::piped())
            .spawn()
        {
            use std::io::Write as _;
            let bytes: Vec<u8> = words.iter().flat_map(|w| w.to_le_bytes()).collect();
            child.stdin.take().unwrap().write_all(&bytes).unwrap();
            let output = child.wait_with_output().unwrap();
            assert!(
                output.status.success(),
                "spirv-val failed: {}",
                String::from_utf8_lossy(&output.stderr)
            );
        }
        let mut in_fn = false;
        let mut blocks: Vec<(u32, Vec<(u32, Vec<u32>)>)> = Vec::new();
        for (op, a) in &insts {
            if *op == 54 {
                in_fn = true;
                blocks.clear();
            } else if *op == 56 {
                in_fn = false;
                let labels: BTreeSet<u32> = blocks.iter().map(|(l, _)| *l).collect();
                let mut preds: BTreeMap<u32, BTreeSet<u32>> = BTreeMap::new();
                for (lbl, bi) in &blocks {
                    assert!(*lbl < bound);
                    let (top, ta) = bi.last().expect("empty block");
                    match *top {
                        249 => {
                            assert!(labels.contains(&ta[0]));
                            preds.entry(ta[0]).or_default().insert(*lbl);
                        }
                        250 => {
                            assert!(labels.contains(&ta[1]) && labels.contains(&ta[2]));
                            preds.entry(ta[1]).or_default().insert(*lbl);
                            preds.entry(ta[2]).or_default().insert(*lbl);
                        }
                        _ => {}
                    }
                }
                for (lbl, bi) in &blocks {
                    for (op, a) in bi {
                        if *op == 245 {
                            assert!(a[1] < bound);
                            let mut inc = BTreeSet::new();
                            let mut k = 3;
                            while k < a.len() {
                                assert!(inc.insert(a[k]), "duplicate OpPhi pred");
                                k += 2;
                            }
                            let expected = preds.get(lbl).cloned().unwrap_or_default();
                            assert_eq!(inc, expected, "OpPhi pred mismatch in L%{lbl}");
                        } else if *op == 246 {
                            assert!(labels.contains(&a[0]) && labels.contains(&a[1]));
                        } else if *op == 247 {
                            assert!(labels.contains(&a[0]));
                        }
                    }
                }
            } else if in_fn {
                if *op == 248 {
                    blocks.push((a[0], Vec::new()));
                } else if let Some((_, bi)) = blocks.last_mut() {
                    bi.push((*op, a.clone()));
                }
            }
        }
    }

    #[test]
    fn canonicalize_nested_loops_with_phi() {
        // Models m0406_2391_s5.spv nested loops with unreachable selection merges + OpPhi at merge.
        let mut m = vec![0x07230203, 0x00010500, 0, 30, 0];
        push(&mut m, 17, &[1]); // OpCapability Shader
        push(&mut m, 14, &[0, 1]); // OpMemoryModel Logical GLSL450
        push(&mut m, 15, &[5, 3, 0x6e69616d, 0]); // OpEntryPoint GLCompute %3 "main"
        push(&mut m, 16, &[3, 17, 1, 1, 1]); // OpExecutionMode %3 LocalSize 1 1 1
        push(&mut m, 19, &[1]); // void
        push(&mut m, 33, &[2, 1]); // fn() -> void
        push(&mut m, 20, &[4]); // bool
        push(&mut m, 41, &[4, 5]); // true
        push(&mut m, 21, &[6, 32, 0]); // u32
        push(&mut m, 43, &[6, 7, 42]); // const 42
        push(&mut m, 54, &[1, 3, 0, 2]); // OpFunction %3
        push(&mut m, 248, &[10]); // entry
        push(&mut m, 249, &[11]); // -> outer header
        push(&mut m, 248, &[11]); // outer header
        push(&mut m, 246, &[22, 21, 0]); // OpLoopMerge %22 %21 None
        push(&mut m, 249, &[12]); // -> outer body
        push(&mut m, 248, &[12]); // outer body
        push(&mut m, 249, &[13]); // -> inner header
        push(&mut m, 248, &[13]); // inner header
        push(&mut m, 246, &[18, 17, 0]); // OpLoopMerge %18 %17 None
        push(&mut m, 249, &[14]); // -> inner body
        push(&mut m, 248, &[14]); // inner body
        push(&mut m, 247, &[16, 0]); // OpSelectionMerge %16 None
        push(&mut m, 250, &[5, 15, 25]); // cond -> break %15, cont %25
        push(&mut m, 248, &[15]); // break arm
        push(&mut m, 249, &[18]); // -> inner merge %18
        push(&mut m, 248, &[25]); // cont arm
        push(&mut m, 249, &[17]); // -> inner cont %17
        push(&mut m, 248, &[16]); // unreachable merge
        push(&mut m, 255, &[]); // OpUnreachable
        push(&mut m, 248, &[17]); // inner cont
        push(&mut m, 249, &[13]); // -> inner header
        push(&mut m, 248, &[18]); // inner merge = outer latch
        push(&mut m, 245, &[6, 26, 7, 15]); // OpPhi from break arm %15
        push(&mut m, 247, &[20, 0]); // OpSelectionMerge %20 None
        push(&mut m, 250, &[5, 19, 24]); // cond -> break %19, cont %24
        push(&mut m, 248, &[19]); // outer break arm
        push(&mut m, 249, &[22]); // -> outer merge %22
        push(&mut m, 248, &[24]); // outer cont arm
        push(&mut m, 249, &[21]); // -> outer cont %21
        push(&mut m, 248, &[20]); // outer unreachable merge
        push(&mut m, 255, &[]); // OpUnreachable
        push(&mut m, 248, &[21]); // outer cont
        push(&mut m, 249, &[11]); // -> outer header
        push(&mut m, 248, &[22]); // outer merge
        push(&mut m, 245, &[6, 27, 26, 19]); // OpPhi from outer break arm %19
        push(&mut m, 253, &[]); // OpReturn
        push(&mut m, 56, &[]); // OpFunctionEnd

        let out = spirv::lower(&m).expect("legalize failed");
        verify_module(&out, true);
        // Zero OpUnreachable blocks remain.
        let mut pos = 5;
        let mut unreach = 0;
        while pos < out.len() {
            let wc = (out[pos] >> 16) as usize;
            if (out[pos] & 0xffff) == 255 {
                unreach += 1;
            }
            pos += wc;
        }
        assert_eq!(unreach, 0);
    }

    #[test]
    fn lower_switch_three_cases_with_phi() {
        // Models 3815-word vertex / k4303.spv 3-case OpSwitch, plus OpPhi at merge block.
        let mut m = vec![0x07230203, 0x00010500, 0, 25, 0];
        push(&mut m, 17, &[1]); // OpCapability Shader
        push(&mut m, 14, &[0, 1]);
        push(&mut m, 15, &[0, 3, 0x6e69616d, 0]); // Vertex
        push(&mut m, 19, &[1]); // void
        push(&mut m, 33, &[2, 1]);
        push(&mut m, 21, &[4, 32, 0]); // u32
        push(&mut m, 43, &[4, 5, 0]); // const 0
        push(&mut m, 43, &[4, 6, 10]); // const 10
        push(&mut m, 43, &[4, 7, 20]); // const 20
        push(&mut m, 43, &[4, 8, 30]); // const 30
        push(&mut m, 43, &[4, 9, 40]); // const 40
        push(&mut m, 54, &[1, 3, 0, 2]);
        push(&mut m, 248, &[10]); // switch header
        push(&mut m, 247, &[15, 0]); // OpSelectionMerge %15 None
        push(&mut m, 251, &[5, 14, 1, 11, 2, 12, 3, 13]); // OpSwitch %5 default=%14
        push(&mut m, 248, &[11]);
        push(&mut m, 249, &[15]);
        push(&mut m, 248, &[12]);
        push(&mut m, 249, &[15]);
        push(&mut m, 248, &[13]);
        push(&mut m, 249, &[15]);
        push(&mut m, 248, &[14]);
        push(&mut m, 249, &[15]);
        push(&mut m, 248, &[15]); // merge with OpPhi from all 4 arms
        push(&mut m, 245, &[4, 16, 6, 11, 7, 12, 8, 13, 9, 14]);
        push(&mut m, 253, &[]);
        push(&mut m, 56, &[]);

        let out = spirv::lower(&m).expect("switch lowering failed");
        verify_module(&out, true);
    }

    #[test]
    fn preserve_switch_with_case_fallthrough() {
        // Legal SPIR-V OpSwitch where case 1 (%11) falls through into case 2 (%12).
        let mut m = vec![0x07230203, 0x00010500, 0, 25, 0];
        push(&mut m, 17, &[1]); // OpCapability Shader
        push(&mut m, 14, &[0, 1]);
        push(&mut m, 15, &[0, 3, 0x6e69616d, 0]); // Vertex
        push(&mut m, 19, &[1]); // void
        push(&mut m, 33, &[2, 1]);
        push(&mut m, 21, &[4, 32, 0]); // u32
        push(&mut m, 43, &[4, 5, 1]); // const 1
        push(&mut m, 43, &[4, 6, 10]);
        push(&mut m, 43, &[4, 7, 20]);
        push(&mut m, 54, &[1, 3, 0, 2]);
        push(&mut m, 248, &[10]); // switch header
        push(&mut m, 247, &[15, 0]); // OpSelectionMerge %15 None
        push(&mut m, 251, &[5, 14, 1, 11, 2, 12]); // OpSwitch %5 default=%14, 1->%11, 2->%12
        push(&mut m, 248, &[11]); // case 1 falls through to case 2 (%12)!
        push(&mut m, 249, &[12]);
        push(&mut m, 248, &[12]); // case 2
        push(&mut m, 249, &[15]);
        push(&mut m, 248, &[14]); // default
        push(&mut m, 249, &[15]);
        push(&mut m, 248, &[15]); // merge
        push(&mut m, 245, &[4, 16, 6, 12, 7, 14]);
        push(&mut m, 253, &[]);
        push(&mut m, 56, &[]);

        verify_module(&m, false);
        let out = spirv::lower(&m).expect("fallthrough switch failed");
        verify_module(&out, false);
        assert_eq!(out.as_ref(), m.as_slice(), "fallthrough OpSwitch must be preserved validly");
    }

    #[test]
    fn lower_int64_uvec2_bitcast_and_lazy_decls() {
        let mut m = vec![0x07230203, 0x00010500, 0, 20, 0];
        push(&mut m, 17, &[1]); // Shader
        push(&mut m, 17, &[11]); // Int64
        push(&mut m, 17, &[5347]); // PhysicalStorageBufferAddresses
        push(&mut m, 14, &[5348, 1]);
        push(&mut m, 15, &[5, 3, 0x6e69616d, 0]);
        push(&mut m, 16, &[3, 17, 1, 1, 1]); // OpExecutionMode %3 LocalSize 1 1 1
        push(&mut m, 71, &[7, 2]); // OpDecorate %7 Block
        push(&mut m, 72, &[7, 0, 35, 0]); // OpMemberDecorate %7 0 Offset 0
        push(&mut m, 19, &[1]); // void
        push(&mut m, 33, &[2, 1]);
        push(&mut m, 21, &[4, 32, 0]); // u32
        push(&mut m, 21, &[5, 64, 0]); // u64
        push(&mut m, 23, &[6, 4, 2]); // uvec2
        push(&mut m, 30, &[7, 4]); // struct { u32 }
        push(&mut m, 32, &[8, 5349, 7]); // ptr PhysicalStorageBuffer
        push(&mut m, 43, &[4, 9, 0]);
        push(&mut m, 44, &[6, 10, 9, 9]); // uvec2(0, 0)
        push(&mut m, 54, &[1, 3, 0, 2]);
        push(&mut m, 248, &[11]);
        push(&mut m, 124, &[5, 12, 10]); // OpBitcast u64 <- uvec2
        push(&mut m, 120, &[8, 13, 12]); // OpConvertUToPtr ptr <- u64
        push(&mut m, 253, &[]);
        push(&mut m, 56, &[]);

        let out = spirv::lower(&m).expect("int64 lowering failed");
        verify_module(&out, true);
        // Must not emit unused sint (OpTypeInt 32 1) or redundant OpCompositeExtract (81).
        let mut pos = 5;
        while pos < out.len() {
            let wc = (out[pos] >> 16) as usize;
            let op = out[pos] & 0xffff;
            let args = &out[pos + 1..pos + wc];
            assert!(!(op == 21 && args[1] == 32 && args[2] == 1), "unused sint emitted");
            assert_ne!(op, 81, "redundant OpCompositeExtract emitted");
            pos += wc;
        }
    }

    #[test]
    fn lower_f16_pack_unpack_uses_valid_glsl_opcodes() {
        let mut m = vec![0x07230203, 0x00010500, 0, 25, 0];
        push(&mut m, 17, &[1]); // Shader
        push(&mut m, 17, &[9]); // Float16
        push(&mut m, 11, &[1, 0x4c534c47, 0x6474732e, 0x3035342e, 0]); // GLSL.std.450
        push(&mut m, 14, &[0, 1]);
        push(&mut m, 15, &[0, 3, 0x6e69616d, 0]); // Vertex
        push(&mut m, 19, &[2]); // void
        push(&mut m, 33, &[4, 2]);
        push(&mut m, 21, &[5, 32, 0]); // u32
        push(&mut m, 22, &[6, 32]); // f32
        push(&mut m, 22, &[7, 16]); // f16
        push(&mut m, 23, &[8, 5, 2]); // uvec2
        push(&mut m, 23, &[9, 6, 4]); // vec4<f32>
        push(&mut m, 23, &[10, 7, 4]); // vec4<f16>
        push(&mut m, 43, &[5, 11, 0]);
        push(&mut m, 44, &[8, 12, 11, 11]); // uvec2(0, 0)
        push(&mut m, 54, &[2, 3, 0, 4]);
        push(&mut m, 248, &[13]);
        push(&mut m, 124, &[10, 14, 12]); // OpBitcast f16vec4 <- uvec2
        push(&mut m, 115, &[9, 15, 14]); // OpFConvert f32vec4 <- f16vec4
        push(&mut m, 115, &[10, 16, 15]); // OpFConvert f16vec4 <- f32vec4
        push(&mut m, 115, &[9, 17, 16]); // OpFConvert f32vec4 <- f16vec4
        push(&mut m, 253, &[]);
        push(&mut m, 56, &[]);

        let out = spirv::lower(&m).expect("f16 lowering failed");
        verify_module(&out, true);
        let mut pos = 5;
        let mut pack_half = 0;
        let mut unpack_half = 0;
        while pos < out.len() {
            let wc = (out[pos] >> 16) as usize;
            let op = out[pos] & 0xffff;
            let args = &out[pos + 1..pos + wc];
            assert_ne!(op, 115, "OpFConvert should be lowered");
            if op == 12 {
                match args[3] {
                    58 => pack_half += 1,   // PackHalf2x16
                    62 => unpack_half += 1, // UnpackHalf2x16
                    other => panic!("unexpected GLSL.std.450 opcode {other}"),
                }
            }
            pos += wc;
        }
        assert_eq!(pack_half, 2);
        assert_eq!(unpack_half, 4);
    }
}
