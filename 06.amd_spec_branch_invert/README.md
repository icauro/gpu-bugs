# 06. Specialization-constant folding inverts a branch predicate on the fallthrough path

On the RX 6800, when a specialization constant (`kSpec = true`) guards an early return on a
two-term `||` predicate, AMD's proprietary shader compiler folds a second test of the same
predicate on the fallthrough path to `true` instead of `false`:

```hlsl
if (kSpec && (kind == 3u || kind == 9u)) return;
bool special = (kind == 3u || kind == 9u);
store(special ? 999.0 : 42.0); // writes 999.0 when kind == 1
```

Both variants use the same 1,480-byte SPIR-V module ([spirv/](spirv)) and differ only in
`VkSpecializationInfo`. `spirv-val` and the Khronos validation layer are clean.

```
.builds\default\amd_spec_branch_invert.exe --variant bad
```

## Compile

Vulkan SDK 1.4.357.0 (DXC 1.9.0.5399) or 1.4.363.1 (DXC 1.9.0.5512); both give the same
module, and it reproduces at `-O3`, `-O1`, and `-Od`:

```
dxc -spirv -fspv-target-env=vulkan1.3 -HV 202x -enable-16bit-types -T cs_6_6 -E cs_main amd_spec_branch_invert.hlsl -Fo amd_spec_branch_invert.spv
spirv-val --target-env vulkan1.3 --scalar-block-layout amd_spec_branch_invert.spv
```

## Results

Input: `kind = 1` for all 64 invocations (expected output: `42.0`).

| Variant | `kSpec` (SpecId 0) | RX 6800 (26.11.2) | GTX 1660 SUPER (621.01) |
|---|---|---|---|
| `bad` | `true` | WRONG: 64 of 64 values are `999`, expected `42` | PASS |
| `good` | `false` | PASS | PASS |

## Generated ISA (RX 6800, 26.11.2)

`v2` is `-1` when `kind == 3 || kind == 9` and `0` otherwise. In `bad`, `v_cmpx_eq_u32_e64 v2, 0`
keeps only the `v2 == 0` lanes and then stores `0x4479c000` (`999.0f`) instead of `0x42280000`
(`42.0f`):

```
; bad (kSpec = true)                             ; good (kSpec = false)
v_cmp_eq_i32_e32  vcc_lo, 9, v2                  v_cmp_eq_i32_e32  vcc_lo, 9, v2
v_cndmask_b32_e64 v3, 0, -1, vcc_lo              v_cndmask_b32_e64 v3, 0, -1, vcc_lo
v_cmp_ne_i32_e32  vcc_lo, 3, v2                  v_cmp_ne_i32_e32  vcc_lo, 3, v2
v_cndmask_b32_e32 v2, -1, v3, vcc_lo             v_cndmask_b32_e32 v2, -1, v3, vcc_lo
s_mov_b64         s[0:1], exec                   v_mov_b32_e32     v3, 0x4479c000    ; 999.0f
v_cmpx_eq_u32_e64 v2, 0         ; keep v2 == 0   v_cmp_ne_i32_e32  vcc_lo, 0, v2
s_cbranch_execz   _L74          ; else return    v_cndmask_b32_e32 v2, 0x42280000, v3, vcc_lo
v_add_co_u32      v0, vcc_lo, s4, v0             v_add_co_u32      v0, vcc_lo, s4, v0
v_add_co_ci_u32   v1, vcc_lo, s5, v1, vcc_lo     v_add_co_ci_u32   v1, vcc_lo, s5, v1, vcc_lo
v_mov_b32_e32     v2, 0x4479c000 ; 999.0f!       global_store_dword v[0:1], v2, off
global_store_dword v[0:1], v2, off               s_endpgm
_L74:
s_endpgm
```

Full dumps: [isa/rx6800_bad.txt](isa/rx6800_bad.txt), [isa/rx6800_good.txt](isa/rx6800_good.txt),
[spirv/amd_spec_branch_invert.spvasm](spirv/amd_spec_branch_invert.spvasm).

## Notes

- A single comparison (`kind == 3u`) passes; the two-term `||` triggers the bug.
- Workaround: guard the second test with `!kSpec && (kind == 3u || kind == 9u)`.
