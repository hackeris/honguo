// SPDX-License-Identifier: GPL-3.0-or-later
// Final pass on metal2vulkan SPIR-V 1.5 after relocation and specialization.
// 1. Replace scalar Int64 by the module's canonical uvec2 (low, high) when
//    `shaderInt64` is absent. Keep the same 8-byte alignment, width, offsets
//    and SSA IDs including Phi references.
// 2. Canonicalize loop-exit selections whose merge block is an unreachable
//    0-predecessor `OpUnreachable` into standard SPIR-V do-while back-edges.
// 3. Lower `OpSwitch` selections into semantically equivalent cascading
//    `OpIEqual` + `OpBranchConditional` chains.
use std::borrow::Cow;
use std::collections::{BTreeMap, BTreeSet, VecDeque};

type Id = u32;
type Words = Vec<u32>;
type Result<T> = std::result::Result<T, String>;

fn emit(out: &mut Words, op: u32, args: &[u32]) {
    out.push(((args.len() as u32 + 1) << 16) | op);
    out.extend_from_slice(args);
}

fn instructions(mut words: &[u32]) -> impl Iterator<Item = (u32, &[u32])> {
    std::iter::from_fn(move || {
        let &head = words.first()?;
        let (instruction, rest) = words.split_at((head >> 16) as usize);
        words = rest;
        Some((head & 0xffff, &instruction[1..]))
    })
}

#[allow(dead_code)]
pub(super) fn lower(words: &[u32]) -> Result<Cow<'_, [u32]>> {
    legalize(words, true)
}

#[allow(dead_code)]
pub(super) fn legalize(words: &[u32], lower_int64: bool) -> Result<Cow<'_, [u32]>> {
    if words.len() < 5 || words[0] != 0x07230203 {
        return Err("invalid module header".into());
    }
    let mut pos = 5;
    let mut wide = false;
    while pos < words.len() {
        let n = (words[pos] >> 16) as usize;
        if n == 0 || n > words.len() - pos {
            return Err("invalid instruction size".into());
        }
        let operands = &words[pos + 1..pos + n];
        if lower_int64 {
            match (words[pos] & 0xffff, operands) {
                (17, [11]) | (21, [_, 64, _]) => wide = true,
                (17, [12]) => return Err("Int64Atomics".into()),
                _ => {}
            }
        }
        pos += n;
    }
    let mut cur: Cow<'_, [u32]> = if lower_int64 && wide {
        Cow::Owned(lower_int64_module(words)?)
    } else {
        Cow::Borrowed(words)
    };
    if let Some(rewritten) = canonicalize_loops(&cur)? {
        cur = Cow::Owned(rewritten);
    }
    if let Some(rewritten) = lower_switches(&cur)? {
        cur = Cow::Owned(rewritten);
    }
    if let Some(rewritten) = lower_f16_pack_unpack(&cur)? {
        cur = Cow::Owned(rewritten);
    }
    Ok(cur)
}

fn lower_int64_module(words: &[u32]) -> Result<Words> {
    if words[1] < 0x00010400 || words[3] > 0x003fffff {
        return Err("unsupported module version or ID bound".into());
    }
    let mut pass = Pass {
        next: words[3],
        ..Pass::default()
    };
    let mut prefix = words[..5].to_vec();
    let mut types = false;
    let mut bases = BTreeSet::new();
    for (op, a) in instructions(&words[5..]) {
        // The source is the translator's typed output. Do not search for IDs in
        // literal words (numeric constants and debug strings may alias an ID).
        match (op, a) {
            (20, [id]) => pass.boolean = *id,
            (21, [id, width, signed]) => {
                if *width == 64 {
                    pass.wide.insert(*id);
                } else {
                    pass.integers.insert(*id, (*width, *signed));
                }
                if *width == 32 && *signed == 0 {
                    pass.uint = *id;
                }
                if *width == 32 && *signed == 1 {
                    pass.sint = *id;
                }
            }
            (23, [id, ty, 2]) if *ty == pass.uint => pass.pair = *id,
            (30, [id, a, b]) if pass.uint != 0 && *a == pass.uint && *b == pass.uint && pass.extended == 0 => {
                pass.extended = *id;
            }
            (32, [id, 5349, _]) => {
                pass.physical.insert(*id);
            }
            (43, [_, id, low, high]) => {
                pass.constants.insert(*id, (*low, *high));
            }
            (11, [id, 0x4c534c47, 0x6474732e, 0x3035342e, 0]) => pass.glsl = *id,
            _ => {}
        }
        if matches!(op, 19..=38) && !a.is_empty() {
            bases.insert(a[0]);
        } else if !matches!(op, 2..=11 | 14..=17 | 71..=75 | 246..=257)
            && a.len() >= 2
            && bases.contains(&a[0])
        {
            pass.values.insert(a[1], a[0]);
        }
    }
    for slot in [&mut pass.uint, &mut pass.boolean, &mut pass.pair] {
        if *slot == 0 {
            *slot = pass.next;
            pass.next += 1;
        }
    }
    emit(&mut pass.decls, 20, &[pass.boolean]);
    emit(&mut pass.decls, 21, &[pass.uint, 32, 0]);
    emit(&mut pass.decls, 23, &[pass.pair, pass.uint, 2]);
    for (op, a) in instructions(&words[5..]) {
        match (op, a) {
            (17, [11]) => continue,
            (5, [id, ..]) if pass.wide.contains(id) => continue,
            (71, [id, ..]) if pass.wide.contains(id) => return Err("decorated Int64 type".into()),
            (19..=39 | 1 | 41..=52 | 54 | 59, _) => types = true,
            _ => {}
        }
        if !types {
            emit(&mut prefix, op, a);
        } else if !(matches!(op, 20 | 21 | 23)
            && [pass.uint, pass.boolean, pass.pair].contains(&a[0]))
        {
            pass.instruction(op, a)?;
        }
    }
    if pass.next > 0x003fffff {
        return Err("SPIR-V ID bound exceeded".into());
    }
    prefix[3] = pass.next;
    pass.remap_types();
    prefix.extend(pass.decls);
    prefix.extend(pass.code);
    Ok(prefix)
}

#[derive(Default)]
struct Pass {
    next: Id,
    uint: Id,
    sint: Id,
    boolean: Id,
    pair: Id,
    glsl: Id,
    wide: BTreeSet<Id>,
    integers: BTreeMap<Id, (u32, u32)>,
    physical: BTreeSet<Id>,
    values: BTreeMap<Id, Id>,
    constants: BTreeMap<Id, (u32, u32)>,
    literals: BTreeMap<u32, Id>,
    extended: Id,
    decls: Words,
    code: Words,
}

impl Pass {
    fn fresh(&mut self) -> Id {
        let id = self.next;
        self.next += 1;
        id
    }

    fn ensure_sint(&mut self) -> Id {
        if self.sint == 0 {
            let id = self.fresh();
            self.sint = id;
            emit(&mut self.decls, 21, &[id, 32, 1]);
        }
        self.sint
    }

    fn ensure_extended(&mut self) -> Id {
        if self.extended == 0 {
            let id = self.fresh();
            self.extended = id;
            emit(&mut self.decls, 30, &[id, self.uint, self.uint]);
        }
        self.extended
    }

    fn literal(&mut self, value: u32) -> Id {
        if let Some(&id) = self.literals.get(&value) {
            return id;
        }
        let id = self.fresh();
        self.literals.insert(value, id);
        emit(&mut self.decls, 43, &[self.uint, id, value]);
        id
    }

    fn binary(&mut self, op: u32, ty: Id, x: Id, y: Id) -> Id {
        let id = self.fresh();
        emit(&mut self.code, op, &[ty, id, x, y]);
        id
    }

    fn bitcast(&mut self, ty: Id, x: Id) -> Id {
        let id = self.fresh();
        emit(&mut self.code, 124, &[ty, id, x]);
        id
    }

    fn choose(&mut self, condition: Id, yes: Id, no: Id) -> Id {
        let id = self.fresh();
        emit(&mut self.code, 169, &[self.uint, id, condition, yes, no]);
        id
    }

    fn split(&mut self, x: Id) -> (Id, Id) {
        if let Some(&(lo, hi)) = self.constants.get(&x) {
            return (self.literal(lo), self.literal(hi));
        }
        let lo = self.binary(81, self.uint, x, 0);
        let hi = self.binary(81, self.uint, x, 1);
        (lo, hi)
    }

    fn join(&mut self, ty: Id, id: Id, (lo, hi): (Id, Id)) {
        emit(&mut self.code, 80, &[ty, id, lo, hi]);
    }

    fn ty(&self, value: Id) -> Id {
        self.values.get(&value).copied().unwrap_or_default()
    }

    fn is_wide(&self, value: Id) -> bool {
        self.wide.contains(&self.ty(value))
    }

    fn arithmetic(&mut self, op: u32, _ty: Id, x: (Id, Id), y: (Id, Id)) -> (Id, Id) {
        let (a, b) = x;
        let (c, d) = y;
        let u = self.uint;
        if matches!(op, 197..=199) {
            return (self.binary(op, u, a, c), self.binary(op, u, b, d));
        }
        // IAddCarry / ISubBorrow / UMulExtended supply the upper word of
        // the low halves. Only cross products survive modulo 2^64.
        let extended = self.ensure_extended();
        let result = self.binary(
            match op {
                128 => 149,
                130 => 150,
                _ => 151,
            },
            extended,
            a,
            c,
        );
        let (lo, carry) = self.split(result);
        let hi = if op == 132 {
            let bc = self.binary(132, u, b, c);
            let ad = self.binary(132, u, a, d);
            let sum = self.binary(128, u, bc, ad);
            self.binary(128, u, carry, sum)
        } else {
            let upper = self.binary(op, u, b, d);
            self.binary(op, u, upper, carry)
        };
        (lo, hi)
    }

    fn compare(&mut self, op: u32, out: Id, x: Id, y: Id) {
        let (a, mut b) = self.split(x);
        let (c, mut d) = self.split(y);
        let flag = self.boolean;
        if matches!(op, 170 | 171) {
            let l = self.binary(op, flag, a, c);
            let h = self.binary(op, flag, b, d);
            emit(
                &mut self.code,
                if op == 170 { 167 } else { 166 },
                &[flag, out, l, h],
            );
            return;
        }
        // Compare the low words as unsigned even for signed comparisons.
        if op % 2 == 1 {
            let sign = self.literal(0x80000000);
            b = self.binary(198, self.uint, b, sign);
            d = self.binary(198, self.uint, d, sign);
        }
        let same = self.binary(170, flag, b, d);
        let low = self.binary(op & !1, flag, a, c);
        let high = self.binary(if op < 176 { 172 } else { 176 }, flag, b, d);
        emit(&mut self.code, 169, &[flag, out, same, low, high]);
    }

    fn shift(&mut self, op: u32, value: Id, amount: Id) -> Result<(Id, Id)> {
        let u = self.uint;
        let (a, b) = self.split(value);
        let n = if self.is_wide(amount) {
            self.split(amount).0
        } else if self.ty(amount) == u {
            amount
        } else if self.ty(amount) == self.sint {
            self.bitcast(u, amount)
        } else {
            return Err("shift amount width".into());
        };
        let z = self.literal(0);
        let mask = self.literal(31);
        let n32 = self.literal(32);
        let k = self.binary(199, u, n, mask);
        let inv = self.binary(130, u, z, k);
        let r = self.binary(199, u, inv, mask);
        let zero = self.binary(170, self.boolean, k, z);
        let small = self.binary(176, self.boolean, n, n32);
        // Neither side of a select may evaluate a shift by 32, even at n=0.
        let (lo, hi) = if op == 196 {
            let low = self.binary(196, u, a, k);
            let carry = self.binary(194, u, a, r);
            let carry = self.choose(zero, z, carry);
            let high = self.binary(196, u, b, k);
            let high = self.binary(197, u, high, carry);
            (self.choose(small, low, z), self.choose(small, high, low))
        } else {
            let high = self.binary(op, u, b, k);
            let carry = self.binary(196, u, b, r);
            let carry = self.choose(zero, z, carry);
            let low = self.binary(194, u, a, k);
            let low = self.binary(197, u, low, carry);
            let fill = if op == 195 {
                self.binary(195, u, b, mask)
            } else {
                z
            };
            (
                self.choose(small, low, high),
                self.choose(small, high, fill),
            )
        };
        Ok((lo, hi))
    }

    fn convert(&mut self, op: u32, dest: Id, out: Id, x: Id) -> Result<()> {
        let src = self.ty(x);
        let u = self.uint;
        if self.wide.contains(&dest) {
            if self.is_wide(x) {
                emit(&mut self.code, 83, &[dest, out, x]);
            } else if op == 117 || op == 124 {
                if op == 117 && !self.physical.contains(&src) {
                    return Err("non-physical pointer cast".into());
                }
                if src == self.pair {
                    emit(&mut self.code, 83, &[dest, out, x]);
                } else {
                    emit(&mut self.code, 124, &[dest, out, x]);
                }
            } else {
                let Some(&(bits, _)) = self.integers.get(&src) else {
                    return Err("non-integer widening".into());
                };
                let lo = if bits < 32 {
                    let t = if op == 114 { self.ensure_sint() } else { u };
                    let temp = self.fresh();
                    emit(&mut self.code, op, &[t, temp, x]);
                    if t == u {
                        temp
                    } else {
                        self.bitcast(u, temp)
                    }
                } else if src == u {
                    x
                } else {
                    self.bitcast(u, x)
                };
                let hi = if op == 114 {
                    let shift = self.literal(31);
                    self.binary(195, u, lo, shift)
                } else {
                    self.literal(0)
                };
                self.join(dest, out, (lo, hi));
            }
        } else if op == 120 || op == 124 {
            if op == 120 && !self.physical.contains(&dest) {
                return Err("non-physical integer cast".into());
            }
            if dest == self.pair {
                emit(&mut self.code, 83, &[dest, out, x]);
            } else {
                emit(&mut self.code, 124, &[dest, out, x]);
            }
        } else {
            let parts = self.split(x);
            let conv = if dest == u {
                83
            } else if self.sint != 0 && dest == self.sint {
                124
            } else {
                op
            };
            emit(&mut self.code, conv, &[dest, out, parts.0]);
        }
        Ok(())
    }

    // Map only type operands. In particular index literals, alignment masks,
    // branch weights, lengths and switch cases must never be renumbered.
    fn remap_types(&mut self) {
        let mut words = self.code.as_mut_slice();
        while !words.is_empty() {
            let (inst, rest) = words.split_at_mut((words[0] >> 16) as usize);
            words = rest;
            let types = match inst[0] & 0xffff {
                28 | 29 => &mut inst[2..3],
                30 | 33 => &mut inst[2..],
                32 => &mut inst[3..4],
                1 | 41..=52 | 54 | 55 | 57 | 59 | 61 | 80..=83 | 124 | 169 | 245 => {
                    &mut inst[1..2]
                }
                _ => continue,
            };
            for ty in types {
                if self.wide.contains(ty) {
                    *ty = self.pair;
                }
            }
        }
    }

    fn instruction(&mut self, op: u32, a: &[Id]) -> Result<()> {
        let result_wide = a.first().is_some_and(|ty| self.wide.contains(ty));
        let x_wide = a.get(2).is_some_and(|&x| self.is_wide(x));
        match (op, a) {
            (21, [_, 64, _]) => {}
            (23, [_, ty, _]) if self.wide.contains(ty) => return Err("vector of Int64".into()),
            (43, [ty, id, lo, hi]) if result_wide => {
                let lo = self.literal(*lo);
                let hi = self.literal(*hi);
                emit(&mut self.code, 44, &[*ty, *id, lo, hi]);
            }
            (28, [_, _, count]) if self.is_wide(*count) => {
                let length = self.index(*count)?;
                emit(&mut self.code, 28, &[a[0], a[1], length]);
            }
            (65..=67 | 70, [_, _, _, indexes @ ..])
                if indexes.iter().any(|&id| self.is_wide(id)) =>
            {
                let mut operands = a[..3].to_vec();
                for &index in indexes {
                    operands.push(self.index(index)?);
                }
                emit(&mut self.code, op, &operands);
            }
            (113 | 114 | 117 | 120 | 124, [ty, id, x]) if result_wide || x_wide => {
                self.convert(op, *ty, *id, *x)?;
            }
            (128 | 130 | 132 | 197..=199, [ty, id, x, y]) if result_wide => {
                let x = self.split(*x);
                let y = self.split(*y);
                let pair = self.arithmetic(op, *ty, x, y);
                self.join(*ty, *id, pair);
            }
            (126 | 200, [ty, id, x]) if result_wide => {
                let bits = self.literal(if op == 126 { 0 } else { u32::MAX });
                let x = self.split(*x);
                let pair = self.arithmetic(if op == 126 { 130 } else { 198 }, *ty, (bits, bits), x);
                self.join(*ty, *id, pair);
            }
            (194..=196, [ty, id, x, n]) if result_wide => {
                let pair = self.shift(op, *x, *n)?;
                self.join(*ty, *id, pair);
            }
            (194..=196, [ty, id, x, n]) if self.is_wide(*n) => {
                let low = self.split(*n).0;
                emit(&mut self.code, op, &[*ty, *id, *x, low]);
            }
            (170..=179, [_, id, x, y]) if x_wide => self.compare(op, *id, *x, *y),
            (12, [ty, id, ext, operation, x, y])
                if result_wide && self.glsl == *ext && matches!(*operation, 38 | 39 | 41 | 42) =>
            {
                let cmp = match operation {
                    38 => 176,
                    39 => 177,
                    41 => 172,
                    _ => 173,
                };
                let cond = self.fresh();
                self.compare(cmp, cond, *x, *y);
                emit(&mut self.code, 169, &[*ty, *id, cond, *x, *y]);
            }
            // Aggregate construction, copies, data flow and memory operations
            // retain IDs. A scalar condition can select a struct in SPIR-V 1.4+.
            (
                1 | 19..=39 | 44 | 46 | 54 | 55 | 57 | 59 | 61..=63 | 80..=83 | 169 | 245 | 254,
                _,
            ) => emit(&mut self.code, op, a),
            (251, [selector, ..]) if self.is_wide(*selector) => return Err("Int64 switch".into()),
            _ if result_wide
                || (x_wide && matches!(op, 109..=205 | 227..=242))
                || (op == 12 && a.iter().skip(4).any(|&v| self.is_wide(v))) =>
            {
                return Err(format!("unsupported Int64 opcode {op}"));
            }
            _ => emit(&mut self.code, op, a),
        }
        Ok(())
    }

    fn index(&mut self, id: Id) -> Result<Id> {
        if !self.is_wide(id) {
            return Ok(id);
        }
        if let Some(&(lo, hi)) = self.constants.get(&id) {
            if hi == ((lo as i32) >> 31) as u32 {
                return Ok(self.literal(lo));
            }
        }
        Err("index exceeds proven signed 32-bit range".into())
    }
}

#[derive(Clone)]
struct Block {
    label: Id,
    insts: Vec<(u32, Vec<u32>)>,
}

fn terminator_targets(op: u32, args: &[u32]) -> Vec<Id> {
    match op {
        249 if !args.is_empty() => vec![args[0]],
        250 if args.len() >= 3 => vec![args[1], args[2]],
        251 if args.len() >= 2 => {
            let mut out = vec![args[1]];
            let mut i = 2;
            while i + 1 < args.len() {
                out.push(args[i + 1]);
                i += 2;
            }
            out
        }
        _ => Vec::new(),
    }
}

fn parse_functions(words: &[u32]) -> (Vec<(u32, Vec<u32>)>, Vec<(Vec<(u32, Vec<u32>)>, Vec<Block>)>) {
    let mut pre = Vec::new();
    let mut funcs = Vec::new();
    let mut in_func = false;
    let mut fn_head = Vec::new();
    let mut blocks: Vec<Block> = Vec::new();
    for (op, a) in instructions(&words[5..]) {
        if !in_func {
            if op == 54 {
                in_func = true;
                fn_head.push((op, a.to_vec()));
            } else {
                pre.push((op, a.to_vec()));
            }
        } else if op == 56 {
            funcs.push((std::mem::take(&mut fn_head), std::mem::take(&mut blocks)));
            in_func = false;
        } else if op == 248 && !a.is_empty() {
            blocks.push(Block {
                label: a[0],
                insts: Vec::new(),
            });
        } else if let Some(b) = blocks.last_mut() {
            b.insts.push((op, a.to_vec()));
        } else {
            fn_head.push((op, a.to_vec()));
        }
    }
    (pre, funcs)
}

fn emit_module(
    header: &[u32],
    bound: u32,
    pre: &[(u32, Vec<u32>)],
    funcs: &[(Vec<(u32, Vec<u32>)>, Vec<Block>)],
) -> Words {
    let mut out = Vec::with_capacity(header.len() + 64);
    out.extend_from_slice(&header[..5]);
    out[3] = bound;
    for (op, a) in pre {
        emit(&mut out, *op, a);
    }
    for (head, blocks) in funcs {
        for (op, a) in head {
            emit(&mut out, *op, a);
        }
        for b in blocks {
            emit(&mut out, 248, &[b.label]);
            for (op, a) in &b.insts {
                emit(&mut out, *op, a);
            }
        }
        emit(&mut out, 56, &[]);
    }
    out
}

/// Rewrite loop-exit selections of the form:
///   L_body_end: OpSelectionMerge %U 0; OpBranchConditional %cond %T %F
///   %T: OpBranch %merge (or %cont)
///   %F: OpBranch %cont  (or %merge)
///   %U: OpUnreachable   (0 predecessors)
///   %cont: OpBranch %header (sole predecessor is the continue arm)
/// into standard SPIR-V do-while back-edges:
///   L_body_end: OpBranch %cont
///   %cont: OpBranchConditional %cond %merge %header
/// removing %T, %F, %U and updating `OpPhi` predecessors in %merge.
fn canonicalize_loops(words: &[u32]) -> Result<Option<Words>> {
    let has_loop = instructions(&words[5..]).any(|(op, _)| op == 246);
    if !has_loop {
        return Ok(None);
    }
    let (mut pre, mut funcs) = parse_functions(words);
    let mut changed = false;
    let mut removed_labels = BTreeSet::new();

    for (_, blocks) in &mut funcs {
        let idx: BTreeMap<Id, usize> = blocks
            .iter()
            .enumerate()
            .map(|(i, b)| (b.label, i))
            .collect();
        let mut preds: BTreeMap<Id, Vec<Id>> = BTreeMap::new();
        for b in blocks.iter() {
            if let Some((op, args)) = b.insts.last() {
                for tgt in terminator_targets(*op, args) {
                    preds.entry(tgt).or_default().push(b.label);
                }
            }
        }

        // Collect loops whose continue block is a pure trampoline `OpBranch %header`.
        let mut loops: Vec<(Id, Id, Id)> = Vec::new();
        for b in blocks.iter() {
            if b.insts.len() >= 2 {
                let (op, args) = &b.insts[b.insts.len() - 2];
                if *op == 246 && args.len() >= 3 {
                    let (header, merge, cont) = (b.label, args[0], args[1]);
                    if let Some(&ci) = idx.get(&cont) {
                        let cb = &blocks[ci];
                        if cb.insts.len() == 1
                            && cb.insts[0].0 == 249
                            && cb.insts[0].1.as_slice() == [header]
                        {
                            loops.push((header, merge, cont));
                        }
                    }
                }
            }
        }
        if loops.is_empty() {
            continue;
        }

        // Map (merge, cont) -> header for O(log n) lookup.
        let mut pair_to_header: BTreeMap<(Id, Id), Id> = BTreeMap::new();
        for &(h, m, c) in &loops {
            pair_to_header.insert((m, c), h);
        }

        struct Rewrite {
            body_idx: usize,
            header: Id,
            merge: Id,
            cont: Id,
            cond: Id,
            true_breaks: bool,
            break_arm: Id,
            dead: [Id; 3],
        }
        let mut rewrites = Vec::new();
        let mut used_conts = BTreeSet::new();

        for (bi, b) in blocks.iter().enumerate() {
            if b.insts.len() < 2 {
                continue;
            }
            let (m_op, m_args) = &b.insts[b.insts.len() - 2];
            let (t_op, t_args) = &b.insts[b.insts.len() - 1];
            if *m_op != 247 || m_args.is_empty() || *t_op != 250 || t_args.len() < 3 {
                continue;
            }
            let u_label = m_args[0];
            let (cond, t_label, f_label) = (t_args[0], t_args[1], t_args[2]);
            if t_label == f_label {
                continue;
            }
            // Check %U is a 0-predecessor pure `OpUnreachable`.
            if preds.get(&u_label).is_some_and(|p| !p.is_empty()) {
                continue;
            }
            let Some(&ui) = idx.get(&u_label) else {
                continue;
            };
            if blocks[ui].insts.len() != 1 || blocks[ui].insts[0].0 != 255 {
                continue;
            }
            // Check %T and %F are pure `OpBranch` blocks whose sole predecessor is `b.label`.
            let (Some(&ti), Some(&fi)) = (idx.get(&t_label), idx.get(&f_label)) else {
                continue;
            };
            if preds.get(&t_label).map(Vec::as_slice) != Some(&[b.label])
                || preds.get(&f_label).map(Vec::as_slice) != Some(&[b.label])
            {
                continue;
            }
            let (tb, fb) = (&blocks[ti], &blocks[fi]);
            if tb.insts.len() != 1
                || tb.insts[0].0 != 249
                || tb.insts[0].1.len() != 1
                || fb.insts.len() != 1
                || fb.insts[0].0 != 249
                || fb.insts[0].1.len() != 1
            {
                continue;
            }
            let (t_tgt, f_tgt) = (tb.insts[0].1[0], fb.insts[0].1[0]);
            let matched = if let Some(&h) = pair_to_header.get(&(t_tgt, f_tgt)) {
                Some((h, t_tgt, f_tgt, true, t_label, f_label))
            } else if let Some(&h) = pair_to_header.get(&(f_tgt, t_tgt)) {
                Some((h, f_tgt, t_tgt, false, f_label, t_label))
            } else {
                None
            };
            let Some((header, merge, cont, true_breaks, break_arm, cont_arm)) = matched else {
                continue;
            };
            // `cont` must have `cont_arm` as its sole predecessor so `cond` dominates `cont`.
            if preds.get(&cont).map(Vec::as_slice) != Some(&[cont_arm]) {
                continue;
            }
            if !used_conts.insert(cont) {
                continue;
            }
            rewrites.push(Rewrite {
                body_idx: bi,
                header,
                merge,
                cont,
                cond,
                true_breaks,
                break_arm,
                dead: [t_label, f_label, u_label],
            });
        }

        if rewrites.is_empty() {
            continue;
        }
        changed = true;
        let mut dead_set = BTreeSet::new();
        for rw in rewrites {
            let b = &mut blocks[rw.body_idx];
            b.insts.pop(); // OpBranchConditional
            b.insts.pop(); // OpSelectionMerge
            b.insts.push((249, vec![rw.cont]));

            let ci = idx[&rw.cont];
            blocks[ci].insts.clear();
            if rw.true_breaks {
                blocks[ci]
                    .insts
                    .push((250, vec![rw.cond, rw.merge, rw.header]));
            } else {
                blocks[ci]
                    .insts
                    .push((250, vec![rw.cond, rw.header, rw.merge]));
            }

            if let Some(&mi) = idx.get(&rw.merge) {
                for (op, args) in &mut blocks[mi].insts {
                    if *op == 245 {
                        let mut k = 3;
                        while k < args.len() {
                            if args[k] == rw.break_arm {
                                args[k] = rw.cont;
                            }
                            k += 2;
                        }
                    } else {
                        break;
                    }
                }
            }
            for d in rw.dead {
                dead_set.insert(d);
                removed_labels.insert(d);
            }
        }
        blocks.retain(|b| !dead_set.contains(&b.label));
    }

    if !changed {
        return Ok(None);
    }
    if !removed_labels.is_empty() {
        pre.retain(|(op, a)| !(*op == 5 && !a.is_empty() && removed_labels.contains(&a[0])));
    }
    Ok(Some(emit_module(words, words[3], &pre, &funcs)))
}

/// Lower every `OpSelectionMerge %M; OpSwitch %sel %default ...` into a
/// semantically equivalent nested `OpIEqual` + `OpSelectionMerge` +
/// `OpBranchConditional` chain, preserving SPIR-V structured CFG nesting,
/// dominance order, and `OpPhi` incoming edges.
fn lower_switches(words: &[u32]) -> Result<Option<Words>> {
    let has_switch = instructions(&words[5..]).any(|(op, _)| op == 251);
    if !has_switch {
        return Ok(None);
    }
    let mut bound = words[3];
    let mut bool_ty: Id = 0;
    let mut int32_types: BTreeSet<Id> = BTreeSet::new();
    let mut values: BTreeMap<Id, Id> = BTreeMap::new();
    let mut bases: BTreeSet<Id> = BTreeSet::new();
    let mut consts: BTreeMap<(Id, u32), Id> = BTreeMap::new();

    for (op, a) in instructions(&words[5..]) {
        match (op, a) {
            (20, [id]) => bool_ty = *id,
            (21, [id, 32, _]) => {
                int32_types.insert(*id);
            }
            (43, [ty, id, val]) if int32_types.contains(ty) => {
                consts.insert((*ty, *val), *id);
            }
            _ => {}
        }
        if matches!(op, 19..=38) && !a.is_empty() {
            bases.insert(a[0]);
        } else if !matches!(op, 2..=11 | 14..=17 | 71..=75 | 246..=257)
            && a.len() >= 2
            && bases.contains(&a[0])
        {
            values.insert(a[1], a[0]);
        }
    }

    let (mut pre, mut funcs) = parse_functions(words);
    let mut new_decls: Vec<(u32, Vec<u32>)> = Vec::new();
    let mut changed = false;

    let fresh = |b: &mut u32| -> Result<Id> {
        let id = *b;
        *b += 1;
        if *b > 0x003fffff {
            return Err("SPIR-V ID bound exceeded".into());
        }
        Ok(id)
    };

    for (_, blocks) in &mut funcs {
        let mut skipped: BTreeSet<Id> = BTreeSet::new();
        loop {
            // Find the first non-skipped block containing `OpSelectionMerge; OpSwitch`.
            let found = blocks.iter().enumerate().find_map(|(si, b)| {
                if skipped.contains(&b.label) || b.insts.len() < 2 {
                    return None;
                }
                let (m_op, m_args) = &b.insts[b.insts.len() - 2];
                let (s_op, s_args) = &b.insts[b.insts.len() - 1];
                if *m_op == 247 && m_args.len() >= 2 && *s_op == 251 && s_args.len() >= 2 {
                    Some((si, m_args[0], m_args[1], s_args.clone()))
                } else {
                    None
                }
            });
            let Some((si, merge, sel_ctrl, s_args)) = found else {
                break;
            };
            let sel = s_args[0];
            let default_lbl = s_args[1];
            let Some(&sel_ty) = values.get(&sel) else {
                return Err("OpSwitch selector type unknown".into());
            };
            if !int32_types.contains(&sel_ty) {
                return Err("OpSwitch selector is not 32-bit int".into());
            }
            if bool_ty == 0 {
                bool_ty = fresh(&mut bound)?;
                new_decls.push((20, vec![bool_ty]));
            }

            // Group non-default case literals by target label (preserving order).
            let mut groups: Vec<(Id, Vec<u32>)> = Vec::new();
            let mut i = 2;
            while i + 1 < s_args.len() {
                let lit = s_args[i];
                let tgt = s_args[i + 1];
                i += 2;
                if tgt == default_lbl {
                    continue;
                }
                if let Some(g) = groups.iter_mut().find(|(t, _)| *t == tgt) {
                    if !g.1.contains(&lit) {
                        g.1.push(lit);
                    }
                } else {
                    groups.push((tgt, vec![lit]));
                }
            }

            // Helper to emit `cond = (sel == lit_0) || ...` into a block.
            fn emit_cond(
                dst: &mut Vec<(u32, Vec<u32>)>,
                lits: &[u32],
                sel: Id,
                sel_ty: Id,
                bool_ty: Id,
                bound: &mut u32,
                consts: &mut BTreeMap<(Id, u32), Id>,
                new_decls: &mut Vec<(u32, Vec<u32>)>,
            ) -> Result<Id> {
                let mut acc: Option<Id> = None;
                for &lit in lits {
                    let cid = match consts.get(&(sel_ty, lit)) {
                        Some(&id) => id,
                        None => {
                            let id = *bound;
                            *bound += 1;
                            if *bound > 0x003fffff {
                                return Err("SPIR-V ID bound exceeded".into());
                            }
                            consts.insert((sel_ty, lit), id);
                            new_decls.push((43, vec![sel_ty, id, lit]));
                            id
                        }
                    };
                    let eq = *bound;
                    *bound += 1;
                    if *bound > 0x003fffff {
                        return Err("SPIR-V ID bound exceeded".into());
                    }
                    dst.push((170, vec![bool_ty, eq, sel, cid]));
                    acc = Some(match acc {
                        None => eq,
                        Some(prev) => {
                            let or = *bound;
                            *bound += 1;
                            if *bound > 0x003fffff {
                                return Err("SPIR-V ID bound exceeded".into());
                            }
                            dst.push((166, vec![bool_ty, or, prev, eq]));
                            or
                        }
                    });
                }
                Ok(acc.unwrap())
            }

            let switch_lbl = blocks[si].label;

            // Case 0: no non-default cases -> `OpBranch %default`.
            if groups.is_empty() {
                changed = true;
                let b = &mut blocks[si];
                b.insts.pop(); // OpSwitch
                b.insts.pop(); // OpSelectionMerge
                b.insts.push((249, vec![default_lbl]));
                continue;
            }

            // Case 1: single non-default group -> `OpSelectionMerge %M; OpBranchConditional`.
            if groups.len() == 1 {
                changed = true;
                let (tgt, lits) = &groups[0];
                let b = &mut blocks[si];
                b.insts.pop(); // OpSwitch
                b.insts.pop(); // OpSelectionMerge
                let cond = emit_cond(
                    &mut b.insts,
                    lits,
                    sel,
                    sel_ty,
                    bool_ty,
                    &mut bound,
                    &mut consts,
                    &mut new_decls,
                )?;
                b.insts.push((247, vec![merge, sel_ctrl]));
                b.insts.push((250, vec![cond, *tgt, default_lbl]));
                continue;
            }

            // Case >= 2: partition blocks inside (si .. merge_idx) by arm reachability,
            // then emit nested `if / else` with fresh intermediate merge blocks so every
            // inner selection has its own unique merge block and valid `OpPhi` forwarding.
            // If any arm falls through into another switch target (legal in SPIR-V OpSwitch,
            // but illegal across nested OpSelectionMerge constructs), preserve this OpSwitch.
            let Some(mi) = blocks.iter().position(|b| b.label == merge) else {
                return Err("OpSwitch merge block missing".into());
            };
            if mi <= si {
                return Err("OpSwitch merge precedes header".into());
            }

            let interior = blocks[si + 1..mi].to_vec();
            let int_map: BTreeMap<Id, usize> = interior
                .iter()
                .enumerate()
                .map(|(k, b)| (b.label, k))
                .collect();

            // BFS from each arm root within `interior` (never crossing `merge`).
            let arm_roots: Vec<Id> = groups
                .iter()
                .map(|(t, _)| *t)
                .chain(std::iter::once(default_lbl))
                .collect();
            let arm_root_set: BTreeSet<Id> = arm_roots
                .iter()
                .copied()
                .filter(|&r| r != merge)
                .collect();
            let mut claimed = vec![false; interior.len()];
            let mut arm_blocks: Vec<Vec<Block>> = Vec::with_capacity(arm_roots.len());
            let mut has_fallthrough = false;
            for &root in &arm_roots {
                let mut vis = BTreeSet::new();
                let mut q = VecDeque::new();
                if root != merge {
                    if let Some(&k) = int_map.get(&root) {
                        if claimed[k] {
                            has_fallthrough = true;
                            break;
                        }
                        vis.insert(k);
                        q.push_back(k);
                    }
                }
                while let Some(k) = q.pop_front() {
                    if let Some((op, args)) = interior[k].insts.last() {
                        for t in terminator_targets(*op, args) {
                            if t == merge {
                                continue;
                            }
                            if t != root && arm_root_set.contains(&t) {
                                has_fallthrough = true;
                                break;
                            }
                            if let Some(&nk) = int_map.get(&t) {
                                if claimed[nk] {
                                    has_fallthrough = true;
                                    break;
                                }
                                if vis.insert(nk) {
                                    q.push_back(nk);
                                }
                            }
                        }
                        if has_fallthrough {
                            break;
                        }
                    }
                }
                if has_fallthrough {
                    break;
                }
                for &k in &vis {
                    claimed[k] = true;
                }
                // Preserve original relative block order (dominance preorder).
                let list = vis.into_iter().map(|k| interior[k].clone()).collect();
                arm_blocks.push(list);
            }
            if has_fallthrough {
                skipped.insert(switch_lbl);
                continue;
            }
            changed = true;
            // Any unreachable leftover interior blocks stay attached to the last arm.
            let leftovers: Vec<Block> = interior
                .iter()
                .enumerate()
                .filter(|(k, _)| !claimed[*k])
                .map(|(_, b)| b.clone())
                .collect();
            if let Some(last) = arm_blocks.last_mut() {
                last.extend(leftovers);
            }

            let m = groups.len(); // >= 2; inner merges are 1..m (m-1 inner selections)
            let mut else_lbls = Vec::with_capacity(m - 1);
            let mut inner_merges = Vec::with_capacity(m - 1);
            for _ in 0..m - 1 {
                else_lbls.push(fresh(&mut bound)?);
                inner_merges.push(fresh(&mut bound)?);
            }

            // Redirect direct branches to `merge` inside arm `j >= 1` to `inner_merges[j - 1]`
            // (and default arm `m` to `inner_merges[m - 2]`). Record which predecessor labels
            // belong to each level so `OpPhi` in `merge` can be split cleanly.
            let mut level_preds: Vec<BTreeSet<Id>> = vec![BTreeSet::new(); m];
            for (arm_i, ablocks) in arm_blocks.iter_mut().enumerate() {
                let target_merge = if arm_i == 0 {
                    merge
                } else {
                    let level = (arm_i - 1).min(m - 2);
                    inner_merges[level]
                };
                for b in ablocks.iter_mut() {
                    if let Some((op, args)) = b.insts.last_mut() {
                        let mut hit = false;
                        match *op {
                            249 if !args.is_empty() && args[0] == merge => {
                                args[0] = target_merge;
                                hit = true;
                            }
                            250 if args.len() >= 3 => {
                                if args[1] == merge {
                                    args[1] = target_merge;
                                    hit = true;
                                }
                                if args[2] == merge {
                                    args[2] = target_merge;
                                    hit = true;
                                }
                            }
                            251 if args.len() >= 2 => {
                                if args[1] == merge {
                                    args[1] = target_merge;
                                    hit = true;
                                }
                                let mut k = 2;
                                while k + 1 < args.len() {
                                    if args[k + 1] == merge {
                                        args[k + 1] = target_merge;
                                        hit = true;
                                    }
                                    k += 2;
                                }
                            }
                            _ => {}
                        }
                        if hit {
                            let lvl = if arm_i == 0 {
                                0
                            } else {
                                arm_i.min(m - 1)
                            };
                            level_preds[lvl].insert(b.label);
                        }
                    }
                }
            }

            // Rewrite switch header `si`.
            {
                let b = &mut blocks[si];
                b.insts.pop(); // OpSwitch
                b.insts.pop(); // OpSelectionMerge
                let cond0 = emit_cond(
                    &mut b.insts,
                    &groups[0].1,
                    sel,
                    sel_ty,
                    bool_ty,
                    &mut bound,
                    &mut consts,
                    &mut new_decls,
                )?;
                b.insts.push((247, vec![merge, sel_ctrl]));
                let t0 = groups[0].0;
                b.insts.push((250, vec![cond0, t0, else_lbls[0]]));
                if t0 == merge {
                    level_preds[0].insert(switch_lbl);
                }
            }

            // Build the replacement block sequence for `(si + 1 .. mi)`.
            let mut rebuilt: Vec<Block> = Vec::new();
            rebuilt.extend(arm_blocks[0].drain(..));
            for j in 1..m {
                let mut eb_insts = Vec::new();
                let cond_j = emit_cond(
                    &mut eb_insts,
                    &groups[j].1,
                    sel,
                    sel_ty,
                    bool_ty,
                    &mut bound,
                    &mut consts,
                    &mut new_decls,
                )?;
                let my_merge = inner_merges[j - 1];
                eb_insts.push((247, vec![my_merge, 0]));
                let true_tgt = if groups[j].0 == merge {
                    level_preds[j].insert(else_lbls[j - 1]);
                    my_merge
                } else {
                    groups[j].0
                };
                let false_tgt = if j + 1 < m {
                    else_lbls[j]
                } else if default_lbl == merge {
                    level_preds[j].insert(else_lbls[j - 1]);
                    my_merge
                } else {
                    default_lbl
                };
                eb_insts.push((250, vec![cond_j, true_tgt, false_tgt]));
                rebuilt.push(Block {
                    label: else_lbls[j - 1],
                    insts: eb_insts,
                });
                rebuilt.extend(arm_blocks[j].drain(..));
            }
            rebuilt.extend(arm_blocks[m].drain(..));

            // Split `OpPhi` instructions in `merge` across `inner_merges` from innermost to outermost.
            let merge_phis: Vec<(Id, Id, Vec<(Id, Id)>)> = blocks[mi]
                .insts
                .iter()
                .take_while(|(op, _)| *op == 245)
                .map(|(_, args)| {
                    let mut pairs = Vec::new();
                    let mut k = 2;
                    while k + 1 < args.len() {
                        pairs.push((args[k], args[k + 1]));
                        k += 2;
                    }
                    (args[0], args[1], pairs)
                })
                .collect();

            // For each inner merge `lvl = m-1` down to `1`, determine incoming edges and build block.
            let mut inner_blocks: Vec<Block> = Vec::new();
            // Track `(phi_result_id, inner_merge_label)` bubbled up from the deeper level.
            let mut bubbled: Option<(Vec<Id>, Id)> = None;
            for lvl in (1..m).rev() {
                let my_lbl = inner_merges[lvl - 1];
                let next_merge = if lvl == 1 {
                    merge
                } else {
                    inner_merges[lvl - 2]
                };
                let my_preds = &level_preds[lvl];
                let has_edges = !my_preds.is_empty() || bubbled.is_some();
                let mut insts = Vec::new();
                if !has_edges {
                    insts.push((255, Vec::new())); // OpUnreachable
                    bubbled = None;
                } else {
                    let mut next_vals = Vec::with_capacity(merge_phis.len());
                    for (pi, (ty, _, pairs)) in merge_phis.iter().enumerate() {
                        let mut phi_args = vec![*ty, 0];
                        for &(val, pred) in pairs {
                            let effective = if pred == switch_lbl && my_preds.contains(&else_lbls[lvl - 1]) {
                                Some(else_lbls[lvl - 1])
                            } else if my_preds.contains(&pred) {
                                Some(pred)
                            } else {
                                None
                            };
                            if let Some(p) = effective {
                                phi_args.push(val);
                                phi_args.push(p);
                            }
                        }
                        if let Some((ref prev_vals, prev_lbl)) = bubbled {
                            phi_args.push(prev_vals[pi]);
                            phi_args.push(prev_lbl);
                        }
                        if phi_args.len() == 4 {
                            // Single incoming edge: forward value directly without a 1-arg OpPhi.
                            next_vals.push(phi_args[2]);
                        } else {
                            let res = fresh(&mut bound)?;
                            phi_args[1] = res;
                            insts.push((245, phi_args));
                            next_vals.push(res);
                        }
                    }
                    insts.push((249, vec![next_merge]));
                    bubbled = Some((next_vals, my_lbl));
                }
                inner_blocks.push(Block {
                    label: my_lbl,
                    insts,
                });
            }

            // Update `OpPhi` instructions in `merge` to keep level-0 preds + bubbled inner merge.
            if !merge_phis.is_empty() {
                let mut new_phis = Vec::with_capacity(merge_phis.len());
                for (pi, (ty, id, pairs)) in merge_phis.iter().enumerate() {
                    let mut phi_args = vec![*ty, *id];
                    for &(val, pred) in pairs {
                        if level_preds[0].contains(&pred) {
                            phi_args.push(val);
                            phi_args.push(pred);
                        }
                    }
                    if let Some((ref prev_vals, prev_lbl)) = bubbled {
                        phi_args.push(prev_vals[pi]);
                        phi_args.push(prev_lbl);
                    }
                    new_phis.push((245, phi_args));
                }
                let rest: Vec<_> = blocks[mi]
                    .insts
                    .iter()
                    .skip(merge_phis.len())
                    .cloned()
                    .collect();
                blocks[mi].insts = new_phis;
                blocks[mi].insts.extend(rest);
            }

            rebuilt.extend(inner_blocks);
            blocks.splice(si + 1..mi, rebuilt);
        }
    }

    if !changed {
        return Ok(None);
    }
    if !new_decls.is_empty() {
        // Append new type/constant declarations at the end of the globals/types/constants
        // section (right before OpFunction) so every referenced type is already declared.
        pre.extend(new_decls);
    }
    Ok(Some(emit_module(words, bound, &pre, &funcs)))
}

const GLSL_PACK_HALF_2X16: u32 = 58;
const GLSL_UNPACK_HALF_2X16: u32 = 62;

/// Lower `uvec2 -> vec4<f16> -> vec4<f32>` (cross-width `OpBitcast` + `OpFConvert`)
/// and `vec4<f32> -> vec4<f16> -> vec4<f32>` round-trip `OpFConvert` pairs into
/// `GLSL.std.450` `PackHalf2x16` / `UnpackHalf2x16` on pure 32-bit vectors.
/// Avoids Bisheng SIGSEGV on cross-width `uvec2 <-> vec4<f16>` in vertex shaders.
fn lower_f16_pack_unpack(words: &[u32]) -> Result<Option<Words>> {
    let mut glsl: Id = 0;
    let mut uint_ty: Id = 0;
    let mut f32_ty: Id = 0;
    let mut f16_ty: Id = 0;
    let mut uvec2_ty: Id = 0;
    let mut f32vec2_ty: Id = 0;
    let mut f32vec4_ty: Id = 0;
    let mut f16vec4_ty: Id = 0;
    let mut bases = BTreeSet::new();
    let mut values: BTreeMap<Id, Id> = BTreeMap::new();
    let mut use_counts: BTreeMap<Id, usize> = BTreeMap::new();

    for (op, a) in instructions(&words[5..]) {
        match (op, a) {
            (11, [id, 0x4c534c47, 0x6474732e, 0x3035342e, 0]) => glsl = *id,
            (21, [id, 32, 0]) => uint_ty = *id,
            (22, [id, 32]) => f32_ty = *id,
            (22, [id, 16]) => f16_ty = *id,
            (23, [id, ty, 2]) if *ty == uint_ty && uint_ty != 0 => uvec2_ty = *id,
            (23, [id, ty, 2]) if *ty == f32_ty && f32_ty != 0 => f32vec2_ty = *id,
            (23, [id, ty, 4]) if *ty == f32_ty && f32_ty != 0 => f32vec4_ty = *id,
            (23, [id, ty, 4]) if *ty == f16_ty && f16_ty != 0 => f16vec4_ty = *id,
            _ => {}
        }
        if matches!(op, 19..=38) && !a.is_empty() {
            bases.insert(a[0]);
        } else if !matches!(op, 2..=11 | 14..=17 | 71..=75 | 246..=257)
            && a.len() >= 2
            && bases.contains(&a[0])
        {
            values.insert(a[1], a[0]);
            for &operand in &a[2..] {
                *use_counts.entry(operand).or_insert(0) += 1;
            }
        } else if matches!(op, 62 | 250 | 251 | 254) {
            for &operand in a {
                *use_counts.entry(operand).or_insert(0) += 1;
            }
        }
    }

    if glsl == 0 || uint_ty == 0 || f32_ty == 0 || f16vec4_ty == 0 || f32vec4_ty == 0 {
        return Ok(None);
    }

    let mut bound = words[3];
    let (mut pre, mut funcs) = parse_functions(words);
    let mut new_decls: Vec<(u32, Vec<u32>)> = Vec::new();
    let mut removed_ids: BTreeSet<Id> = BTreeSet::new();
    let mut changed = false;

    let mut ensure_f32vec2 = |b: &mut u32, decls: &mut Vec<(u32, Vec<u32>)>| -> Result<Id> {
        if f32vec2_ty == 0 {
            let id = *b;
            *b += 1;
            if *b > 0x003fffff {
                return Err("SPIR-V ID bound exceeded".into());
            }
            f32vec2_ty = id;
            decls.push((23, vec![id, f32_ty, 2]));
        }
        Ok(f32vec2_ty)
    };

    for (_, blocks) in &mut funcs {
        for b in blocks.iter_mut() {
            let mut out = Vec::with_capacity(b.insts.len());
            let mut i = 0;
            while i < b.insts.len() {
                if i + 1 < b.insts.len() {
                    let (op0, ref a0) = b.insts[i];
                    let (op1, ref a1) = b.insts[i + 1];
                    // Pattern 1: %h = OpBitcast %f16vec4 %uvec2; %f = OpFConvert %f32vec4 %h
                    if op0 == 124
                        && a0.len() == 3
                        && a0[0] == f16vec4_ty
                        && uvec2_ty != 0
                        && values.get(&a0[2]) == Some(&uvec2_ty)
                        && op1 == 115
                        && a1.len() == 3
                        && a1[0] == f32vec4_ty
                        && a1[2] == a0[1]
                        && use_counts.get(&a0[1]).copied().unwrap_or(0) == 1
                    {
                        let v2_ty = ensure_f32vec2(&mut bound, &mut new_decls)?;
                        if bound + 4 > 0x003fffff {
                            return Err("SPIR-V ID bound exceeded".into());
                        }
                        let lo = bound;
                        let hi = bound + 1;
                        let u0 = bound + 2;
                        let u1 = bound + 3;
                        bound += 4;
                        let src = a0[2];
                        let dst = a1[1];
                        out.push((81, vec![uint_ty, lo, src, 0])); // OpCompositeExtract 0
                        out.push((81, vec![uint_ty, hi, src, 1])); // OpCompositeExtract 1
                        out.push((12, vec![v2_ty, u0, glsl, GLSL_UNPACK_HALF_2X16, lo]));
                        out.push((12, vec![v2_ty, u1, glsl, GLSL_UNPACK_HALF_2X16, hi]));
                        out.push((79, vec![f32vec4_ty, dst, u0, u1, 0, 1, 2, 3])); // OpVectorShuffle
                        removed_ids.insert(a0[1]);
                        changed = true;
                        i += 2;
                        continue;
                    }
                    // Pattern 2: %h = OpFConvert %f16vec4 %f_in; %f_out = OpFConvert %f32vec4 %h
                    if op0 == 115
                        && a0.len() == 3
                        && a0[0] == f16vec4_ty
                        && values.get(&a0[2]) == Some(&f32vec4_ty)
                        && op1 == 115
                        && a1.len() == 3
                        && a1[0] == f32vec4_ty
                        && a1[2] == a0[1]
                        && use_counts.get(&a0[1]).copied().unwrap_or(0) == 1
                    {
                        let v2_ty = ensure_f32vec2(&mut bound, &mut new_decls)?;
                        if bound + 6 > 0x003fffff {
                            return Err("SPIR-V ID bound exceeded".into());
                        }
                        let lo_f = bound;
                        let hi_f = bound + 1;
                        let p0 = bound + 2;
                        let p1 = bound + 3;
                        let u0 = bound + 4;
                        let u1 = bound + 5;
                        bound += 6;
                        let src = a0[2];
                        let dst = a1[1];
                        out.push((79, vec![v2_ty, lo_f, src, src, 0, 1])); // OpVectorShuffle 0,1
                        out.push((79, vec![v2_ty, hi_f, src, src, 2, 3])); // OpVectorShuffle 2,3
                        out.push((12, vec![uint_ty, p0, glsl, GLSL_PACK_HALF_2X16, lo_f]));
                        out.push((12, vec![uint_ty, p1, glsl, GLSL_PACK_HALF_2X16, hi_f]));
                        out.push((12, vec![v2_ty, u0, glsl, GLSL_UNPACK_HALF_2X16, p0]));
                        out.push((12, vec![v2_ty, u1, glsl, GLSL_UNPACK_HALF_2X16, p1]));
                        out.push((79, vec![f32vec4_ty, dst, u0, u1, 0, 1, 2, 3])); // OpVectorShuffle
                        removed_ids.insert(a0[1]);
                        changed = true;
                        i += 2;
                        continue;
                    }
                }
                out.push(b.insts[i].clone());
                i += 1;
            }
            b.insts = out;
        }
    }

    if !changed {
        return Ok(None);
    }
    if !removed_ids.is_empty() {
        pre.retain(|(op, a)| !(matches!(*op, 5 | 71) && !a.is_empty() && removed_ids.contains(&a[0])));
    }
    pre.extend(new_decls);
    Ok(Some(emit_module(words, bound, &pre, &funcs)))
}
