// SPDX-License-Identifier: MIT
// Surgical `.tpak` patch v2 for `test_mixed_tier_tpak`:
// Patches ONLY `getPatchableBonus(v)` from `v * 10 + 1` to `v * 100 + 7`
// without modifying `@dong/ui` lifecycle exports (`__dong_*`) or module globals.

export function getPatchableBonus(v: i32): i64 {
  return toI64(v) * 100 + 7;
}
