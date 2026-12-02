# Entity fixes inventory

- `baseq2/`, `juggernaut/`: live. `cook --mcbsp` resolves
  `<map>@<crc>.ent` from here at bake time; `sync` never ships raw
  `.ent` files (see `cook/mcbsp.py:resolve_entity_fix`).
  `power2@65e4.ent`, `city2@4cc5.ent` and `city3@1de5.ent` carry
  Makroncast-only quest changes on top of the Yamagi base — do not
  overwrite them with upstream copies.
- `rogue/`, `xatrix/`: staged from yquake2remaster (BjossiAlfreds
  fixes: self-targeting triggers, stale classnames, secret sounds,
  missing targetnames), PENDING. They use plain `<map>.ent` names
  and there are no mission-pack PAKs in the tree, so nothing consumes
  them yet. To activate when mission packs ship: pin each to
  `<map>@<crc>.ent` against the shipped BSP entity lump and extend
  the cook to the new gamedirs (today it only reads `baseq2/`).
