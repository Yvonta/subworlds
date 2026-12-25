-- Subworlds step 3 seed: the family home as a published map.
--
-- One map document for one world: the presence/audio geometry
-- Axon uses (bounds, rooms, walls, doors, spawns) plus the
-- objects array the Subworlds client renders (Afterlife
-- design 3 + 3A) - the same house the client drew hardcoded
-- in step 1, now as data, with two smart blocks (step 4): a
-- sliding front door and a wall clock.
--
-- Before running: set the two variables below. @worldid is
-- the world this map belongs to (the family home is world 1
-- in Dirk's setup, and the client's worldid config key must
-- name the same world). @createdby is a users.id (the map
-- rows carry a foreign key to it) - the world owner's id.
-- Re-running replaces version 1 of that world's map, so an
-- edited familyhome-map.json can be loaded the same way.
--
--   mariadb yvontaapi < seed/familyhome-map.sql
--
-- NO_BACKSLASH_ESCAPES keeps the JSON string escapes (the
-- scripts' \" sequences) literal inside the string below.
SET @worldid := 1;
SET @createdby := 1;
SET SESSION sql_mode = CONCAT(@@SESSION.sql_mode, ',NO_BACKSLASH_ESCAPES');
SET @geometry := '{"bounds":{"max":[40,10,40],"min":[-40,0,-40]},"doors":[{"audioleak":0.3,"passable":true,"rooma":"garden","roomb":"livingroom"}],"floors":[{"key":"ground"}],"objects":[{"colour":[150,138,120],"id":"floor","position":[0,-0.05,-8],"size":[11,0.1,9],"type":"box"},{"colour":[196,178,150],"id":"backwall","position":[0,1.5,-12.5],"size":[11,3,0.3],"type":"box"},{"colour":[196,178,150],"id":"leftwall","position":[-5.5,1.5,-8],"size":[0.3,3,9],"type":"box"},{"colour":[196,178,150],"id":"rightwall","position":[5.5,1.5,-8],"size":[0.3,3,9],"type":"box"},{"colour":[196,178,150],"id":"frontwallleft","position":[-3.05,1.5,-3.5],"size":[4.9,3,0.3],"type":"box"},{"colour":[196,178,150],"id":"frontwallright","position":[3.05,1.5,-3.5],"size":[4.9,3,0.3],"type":"box"},{"colour":[196,178,150],"id":"lintel","position":[0,2.6,-3.5],"size":[1.2,0.8,0.3],"type":"box"},{"colour":[140,70,50],"id":"roof","position":[0,3.25,-8],"size":[12,0.25,10],"type":"box"},{"colour":[127,106,79],"id":"treetrunk1","position":[-9,1,-2],"size":[0.4,2,0.4],"type":"box"},{"colour":[0,117,44],"id":"treeball1","position":[-9,3,-2],"size":[1.4],"type":"sphere"},{"colour":[127,106,79],"id":"treetrunk2","position":[10,1,-14],"size":[0.4,2,0.4],"type":"box"},{"colour":[0,117,44],"id":"treeball2","position":[10,3.2,-14],"size":[1.6],"type":"sphere"},{"colour":[146,102,64],"fields":{"slidespeed":2},"id":"frontdoor","label":"deur","position":[0,1.1,-3.5],"script":"var open = false;\nvar current = 0;\nvar speed = fields.slidespeed || 2.0;\nfunction slide(dt) {\n  var want = open ? -1.15 : 0;\n  var step = speed * dt;\n  if (current < want) current = Math.min(want, current + step);\n  if (current > want) current = Math.max(want, current - step);\n  setOffset(current, 0, 0);\n}\nfunction onApproach() { open = true; }\nfunction onLeave() { open = false; }\nfunction onUse() { open = !open; }\nfunction onTick(dt) { slide(dt); }\n","size":[1.2,2.2,0.18],"type":"box"},{"colour":[36,38,46],"id":"wallclock","label":"--:--:--","position":[2.2,2.2,-3.28],"script":"function pad(n) { return (n < 10 ? \"0\" : \"\") + n; }\nfunction onTick(dt) {\n  var t = Math.floor(now());\n  var h = Math.floor(t / 3600) % 24;\n  var m = Math.floor(t / 60) % 60;\n  var s = t % 60;\n  setLabel(pad(h) + \":\" + pad(m) + \":\" + pad(s));\n}\n","size":[1.1,0.55,0.12],"type":"box"}],"rooms":[{"audio":"hard","floor":"ground","key":"livingroom","max":[5.5,3,-3.5],"min":[-5.5,0,-12.5],"priority":1,"shape":"box"},{"audio":"soft","floor":"ground","key":"garden","max":[40,10,40],"min":[-40,0,-40],"priority":0,"shape":"box"}],"spawns":[{"kind":"default","x":0,"y":0,"z":3},{"kind":"visitor","x":0,"y":0,"z":6},{"kind":"clone","x":0,"y":0,"z":-8}],"walls":[{"blocksaudio":true,"blocksmovement":true,"x1":-5.5,"x2":5.5,"z1":-12.5,"z2":-12.5},{"blocksaudio":true,"blocksmovement":true,"x1":-5.5,"x2":-5.5,"z1":-12.5,"z2":-3.5},{"blocksaudio":true,"blocksmovement":true,"x1":5.5,"x2":5.5,"z1":-12.5,"z2":-3.5},{"blocksaudio":true,"blocksmovement":true,"x1":-5.5,"x2":-0.6,"z1":-3.5,"z2":-3.5},{"blocksaudio":true,"blocksmovement":true,"x1":0.6,"x2":5.5,"z1":-3.5,"z2":-3.5}]}';
INSERT INTO mapversions
  (worldid, version, status, geometry, geometryhash, draftrevision, createdby, publishedat)
VALUES
  (@worldid, 1, 'published', @geometry, UNHEX(SHA2(@geometry, 256)), 1, @createdby, NOW())
ON DUPLICATE KEY UPDATE
  geometry = VALUES(geometry),
  geometryhash = VALUES(geometryhash),
  status = 'published',
  publishedat = NOW();
