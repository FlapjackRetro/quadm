# Familiar layout pool

MapRandomizer v124 generates Familiar layouts on demand. QuadM bundles 21 pregenerated layouts so a seed can be generated offline. The seed chooses the layout and rolls its own start, objectives, doors and item placement. The saved seed contains the resulting map.

The layouts were generated with the v124 Familiar preset, Basic skill and a ship start using [map-gen revision aea3171](https://github.com/blkerby/map-gen/tree/aea3171dbc3d463576fed423fa5aefcc5f0df853) and the round 23300 Zebes model specified in [the updated model manifest](https://github.com/blkerby/map-gen/blob/2e76f37fcb8d8c9cd35fe59e3efd004e7b398ebc/Dockerfile). The generator produced 33 complete maps. A separate check enforced the v124 area bounds of 62 by 31 tiles and verified that the ship, Kraid, Ridley, Phantoon, Draygon and Mother Brain appeared in their home areas. Twelve layouts were dropped because two saves or two refills were connected directly or through one intervening room.

`maps-0.avro` uses the pinned MapRandomizer checkout’s `rust/data/schema/map.avsc` schema. The backend reads it through the same offline repository as Small, Standard and Wild.
