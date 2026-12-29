// SPDX-License-Identifier: GPL-3.0-or-later
// Final pass on metal2vulkan SPIR-V 1.5 after relocation and specialization.
// Replace scalar Int64 by the module's canonical uvec2 (low, high). Keep the
// same 8-byte alignment, width, offsets and SSA IDs including Phi references.
// OpBitcast can convert a PhysicalStorageBuffer pointer to/from
// a two-word vector without Int64 (SPV_KHR_physical_storage_buffer).
use std::borrow::Cow;
use std::collections::{BTreeMap, BTreeSet};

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

pub(super) fn lower(words: &[u32]) -> Result<Cow<'_, [u32]>> {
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
        match (words[pos] & 0xffff, operands) {
            (17, [11]) | (21, [_, 64, _]) => wide = true,
            (17, [12]) => return Err("Int64Atomics".into()),
            _ => {}
        }
        pos += n;
    }
    if !wide {
        return Ok(Cow::Borrowed(words));
    }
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
    for slot in [
        &mut pass.uint,
        &mut pass.sint,
        &mut pass.boolean,
        &mut pass.pair,
    ] {
        if *slot == 0 {
            *slot = pass.next;
            pass.next += 1;
        }
    }
    emit(&mut pass.decls, 20, &[pass.boolean]);
    emit(&mut pass.decls, 21, &[pass.uint, 32, 0]);
    emit(&mut pass.decls, 21, &[pass.sint, 32, 1]);
    emit(&mut pass.decls, 23, &[pass.pair, pass.uint, 2]);
    pass.extended = pass.fresh();
    emit(&mut pass.decls, 30, &[pass.extended, pass.uint, pass.uint]);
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
            && [pass.uint, pass.sint, pass.boolean, pass.pair].contains(&a[0]))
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
    Ok(Cow::Owned(prefix))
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
        let result = self.binary(
            match op {
                128 => 149,
                130 => 150,
                _ => 151,
            },
            self.extended,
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
            let parts = if self.is_wide(x) {
                self.split(x)
            } else if op == 117 || op == 124 {
                if op == 117 && !self.physical.contains(&src) {
                    return Err("non-physical pointer cast".into());
                }
                let v = if src == self.pair {
                    x
                } else {
                    self.bitcast(self.pair, x)
                };
                self.split(v)
            } else {
                let Some(&(bits, _)) = self.integers.get(&src) else {
                    return Err("non-integer widening".into());
                };
                let lo = if bits < 32 {
                    let t = if op == 114 { self.sint } else { u };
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
                (lo, hi)
            };
            self.join(dest, out, parts);
        } else {
            let parts = self.split(x);
            if op == 120 || op == 124 {
                if op == 120 && !self.physical.contains(&dest) {
                    return Err("non-physical integer cast".into());
                }
                if dest == self.pair {
                    self.join(dest, out, parts);
                } else {
                    let v = self.fresh();
                    self.join(self.pair, v, parts);
                    emit(&mut self.code, 124, &[dest, out, v]);
                }
            } else {
                let conv = if dest == u {
                    83
                } else if dest == self.sint {
                    124
                } else {
                    op
                };
                emit(&mut self.code, conv, &[dest, out, parts.0]);
            }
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
                1 | 41..=52 | 54 | 55 | 57 | 59 | 61 | 80..=83 | 169 | 245 => &mut inst[1..2],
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
