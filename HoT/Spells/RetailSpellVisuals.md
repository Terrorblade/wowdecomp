# Retail spell visual tables

The decomp client can play spell visuals in the retail (Midnight, 12.x) event model next to the stock 3.3.5 ones. The data comes from the custom DBC files below. Every file is optional. A spell with no `RetailSpellXSpellVisual` row keeps its stock `Spell.dbc` SpellVisual, and the legacy client never reads these files. That means a spell can keep a downconverted stock visual (CreatureForge) for the legacy client while the decomp plays the retail one.

All files are plain WDBC, four bytes per column, no strings. Columns are int32 unless marked float. Column 0 is always the row ID. The tables keep retail IDs as they are, so retail SpellVisual, SpellVisualKit and SpellVisualMissileSet IDs need no remapping.

The source of the files is the `dbc` MySQL schema, tables `retailspellxspellvisual`, `retailspellvisual`, `retailspellvisualevent`, `retailspellvisualkit`, `retailspellvisualkiteffect`, `retailspellvisualkitmodelattach`, `retailspellvisualanim` and `retailspellvisualmissile`, created by HoTEmulator `sql/updates/world/3.3.5/2027_01_02_00_world.sql`. The bindings that turn them into DBC files are the matching `Retail*.txt` files in HoTClient `_DO_NOT_PACKAGE/Spell_Editor/Spell_Editor_Bindings`, and those hold the exact column names. CreatureForge writes these tables for every spell visual it exports.

## What has to be remapped

These columns point into our own stock tables, so the import has to translate them, or add rows and point at those:

| Column | Points at |
|---|---|
| any `EffectNameID` | our `SpellVisualEffectName.dbc` (model path and scale), not the retail one |
| `SoundKitID`, `AnimEventSoundID`, the Effect of a type 5 kit effect | our `SoundEntries.dbc` |
| `MissileMotionID` | our `SpellMissileMotion.dbc` |
| `SpellID` in RetailSpellXSpellVisual | our `Spell.dbc` |

Animation IDs are used as they are. IDs above 505 only play on models that carry that sequence (modern M2s do), other models fall back through AnimationData. AnimKit IDs are retail ids into the RetailAnimKit tables below, write them as they are. Positioner IDs are kept but not used yet.

## RetailSpellXSpellVisual.dbc

Which retail visual a spell plays. If a spell has several rows, the highest Priority wins and rows with the same Priority are picked at random by Probability.

| # | Column | Notes |
|---|---|---|
| 0 | ID | retail SpellXSpellVisual ID, or any unique ID |
| 1 | SpellID | our spell |
| 2 | SpellVisualID | RetailSpellVisual ID |
| 3 | Probability | float |
| 4 | Priority | |
| 5 | DifficultyID | only 0 is used for now |

## RetailSpellVisual.dbc

| # | Column | Notes |
|---|---|---|
| 0 | ID | |
| 1-3 | MissileCastOffset x, y, z | float |
| 4-6 | MissileImpactOffset x, y, z | float |
| 7 | AnimEventSoundID | ours, see above |
| 8 | Flags | retail SpellVisual.Flags as is |
| 9 | MissileAttachment | |
| 10 | MissileDestinationAttachment | |
| 11 | MissileCastPositionerID | |
| 12 | MissileImpactPositionerID | |
| 13 | HostileSpellVisualID | what an enemy of the caster sees instead |
| 14 | CasterSpellVisualID | what the caster and their own pets see instead |
| 15 | SpellVisualMissileSetID | |
| 16 | DamageNumberDelay | ms |
| 17 | LowViolenceSpellVisualID | |
| 18 | RaidSpellVisualMissileSetID | |

## RetailSpellVisualEvent.dbc

| # | Column | Notes |
|---|---|---|
| 0 | ID | |
| 1 | SpellVisualID | parent |
| 2 | StartEvent | see the event list |
| 3 | EndEvent | |
| 4 | StartMinOffsetMs | |
| 5 | StartMaxOffsetMs | |
| 6 | EndMinOffsetMs | |
| 7 | EndMaxOffsetMs | |
| 8 | TargetType | 1 caster, 2 target, 3 destination, 4 target unless it is the caster, 5 missile destination |
| 9 | SpellVisualKitID | RetailSpellVisualKit ID |
| 10 | StartEmpowerStage | |
| 11 | EndEmpowerStage | |

Events: 1 precast start, 2 precast end, 3 cast, 4 missile fired, 5 missile arrived, 6 impact, 7 aura applied, 8 aura removed, 9 and 10 area trigger start and end, 11 and 12 channel start and end, 13 never (a kit that is never stopped), 14 and 15 area trigger occupied start and end, 16 and 17 area trigger empty start and end. 18 to 24 are empower stages and are not played yet.

Area trigger rows (9, 10, 14 to 17) play on a dynamic object of type 3, the server's spell area trigger, and follow it as it moves. The server sends its state in SMSG_AREA_TRIGGER_UPDATE (1546): guid, uint32 field flags (0x400 is HasPlayers), int32 SpellForVisuals, uint8 shape, 8 float shape values, int32 total duration, uint32 elapsed, uint32 TimeToTargetScale, int32 AnimId, int32 AnimKitId, uint32 DecalPropertiesId, guid of the unit it is attached to, then uint8 path type. Path type 1 is a spline: uint32 time to target, uint32 time moved so far, uint8 point count and the points as xyz floats. When the trigger spawns the client plays the rows starting at 9 and ending at 10 or 13, then 14 if a player is inside or 16 if not. It swaps 14 and 16 when HasPlayers changes. On removal it ends them, so 10, 15 and 17 rows play as one shots. The visual comes from SpellForVisuals when set, otherwise from the spell that made the trigger.

## RetailSpellVisualKit.dbc

| # | Column | Notes |
|---|---|---|
| 0 | ID | |
| 1 | ClutterLevel | |
| 2 | FallbackSpellVisualKitID | |
| 3 | DelayMin | ms |
| 4 | DelayMax | ms |
| 5 | Flags0 | retail Flags[0] |
| 6 | Flags1 | retail Flags[1] |

## RetailSpellVisualKitEffect.dbc

| # | Column | Notes |
|---|---|---|
| 0 | ID | |
| 1 | ParentSpellVisualKitID | |
| 2 | EffectType | retail enum, see below |
| 3 | Effect | ID in the table the type names |

Types the client plays today: 2 model attach (Effect is a RetailSpellVisualKitModelAttach ID), 5 sound (Effect is our SoundEntries ID), 6 animation (Effect is a RetailSpellVisualAnim ID). Rows of other types load and are skipped, so import them anyway: 1 procedural, 3 and 4 camera effect, 7 shadowy, 8 emission, 9 outline, 10 unit sound, 11 dissolve, 12 edge glow, 13 beam, 14 client scene, 16 gradient, 17 barrage, 18 rope, 19 screen effect, 20 decal.

## RetailSpellVisualKitModelAttach.dbc

| # | Column | Notes |
|---|---|---|
| 0 | ID | |
| 1 | ParentSpellVisualKitID | |
| 2-4 | Offset x, y, z | float |
| 5-7 | OffsetVariation x, y, z | float |
| 8 | EffectNameID | ours, see above |
| 9 | AttachmentID | -1 means no attachment |
| 10 | PositionerID | |
| 11 | Yaw | float, radians |
| 12 | Pitch | float |
| 13 | Roll | float |
| 14 | YawVariation | float |
| 15 | PitchVariation | float |
| 16 | RollVariation | float |
| 17 | Scale | float |
| 18 | ScaleVariation | float |
| 19 | StartAnimID | -1 for none |
| 20 | AnimID | -1 for none |
| 21 | EndAnimID | -1 for none |
| 22 | AnimKitID | the kit drives the effect model instead of the start, loop and end anims. When the effect ends the kit's OneShotStopAnimKitID plays out first |
| 23 | Flags | 0x8: on an area trigger the model is sized like retail AreaTriggerComputeScale, shape radius divided by the effect's AreaEffectSize (retail EffectRadius) or else the model's bounding radius, then times Scale, and the effect name min and max do not clamp it. 0x1: the loop anim keeps the variation the start anim played. 0x80: the start anim plays variation 0, sped up or slowed so it ends when the row's end event fires (cast end, channel end, or an end that already fired). When the end is not known yet it plays at normal speed, retail divides by a garbage span there. 0x2: the model copies its owner unit's pose every frame (retail AnimKitManagerSyncModel), plays no anims of its own and skips the $HIT wound animation. 0x20: the model hides when its AnimKit finishes. 0x400: the scale is RetailGlobalCurve type 26 evaluated at the spell's first effect radius (following TRIGGER_MISSILE 32 and 148 into the triggered spell, 10 deep at most), replacing Scale and ScaleVariation when it is not 0. Other flags are not read yet |
| 24 | StartDelay | float, seconds |
| 25 | StartDelayVariation | float, seconds (retail column Field_9_0_1_33978_021) |

## RetailSpellVisualAnim.dbc

| # | Column | Notes |
|---|---|---|
| 0 | ID | |
| 1 | InitialAnimID | -1 for none |
| 2 | LoopAnimID | -1 for none |
| 3 | AnimKitID | when set the kit plays on the unit and InitialAnimID and LoopAnimID are ignored, like retail CUnitDisplay. Bones the kit holds skip the stock unit animation calls, except that the full body set gives way to walking, running, falling and swimming |

## RetailSpellVisualMissile.dbc

| # | Column | Notes |
|---|---|---|
| 0 | ID | |
| 1 | SpellVisualMissileSetID | parent |
| 2-4 | CastOffset x, y, z | float |
| 5-7 | ImpactOffset x, y, z | float |
| 8 | EffectNameID | ours, the missile model |
| 9 | SoundKitID | ours, the missile loop sound |
| 10 | Attachment | |
| 11 | DestinationAttachment | |
| 12 | CastPositionerID | |
| 13 | ImpactPositionerID | |
| 14 | FollowGroundHeight | |
| 15 | FollowGroundDropSpeed | |
| 16 | FollowGroundApproach | |
| 17 | Flags | |
| 18 | MissileMotionID | ours |
| 19 | AnimKitID | |
| 20 | DecayTimeAfterImpact | ms |

## RetailGlobalCurve.dbc, RetailCurve.dbc, RetailCurvePoint.dbc

Retail GlobalCurve, Curve and CurvePoint copied as they are, read by `HoT/DB/ParameterCurve` (a port of retail ParameterCurve_C). GlobalCurve is ID, CurveID, Type, Subtype. Curve is ID, Type, Flags. CurvePoint is ID, PosX, PosY, PosPreSquishX, PosPreSquishY, CurveID, OrderIndex. Curve Type 0 is linear, 1 cosine (catmull from 4 points), 2 bezier, 3 linear, 4 always 0, 5 step. Only GlobalCurve type 26 (area warning model scale, for attach flag 0x400) is read so far.

## RetailAnimKit tables

RetailAnimKit, RetailAnimKitSegment, RetailAnimKitConfig, RetailAnimKitConfigBoneSet, RetailAnimKitBoneSet, RetailAnimKitBoneSetAlias and RetailAnimKitPriority are the retail tables of the same names copied as they are, with the retail column order. `HoT/Animation/AnimKit` is a port of the retail AnimKit engine that plays them on a CM2Model, `HoT/Animation/UnitAnimKits` keeps one manager per unit. Retail animation replacement sets do not exist in 3.3.5, so segments never swap their anim through one. LowDefAnimKitID is not read.
