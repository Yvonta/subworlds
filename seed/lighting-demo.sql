-- Subworlds step 6 seed: the lighting demo - a tiny world
-- that shows the new light in one place. NOT the family
-- home: load it into its own world (a fresh world id of
-- your choosing), not over the family home's map.
--
-- Seven objects under a daynight sky: a stone ground
-- slab, a brick wall (its generated normal map shows in
-- raking sunlight), a lamp post whose lamp switches
-- itself on at dusk and off at dawn (timeOfDay +
-- setLight), a metal box for the sun's glint, a glass
-- box, and a small garden lamp that burns as a plain
-- map light, no script. Come back at night (or wait):
-- the sun, the sky and the stars follow the clock.
--
-- Before running: set the two variables below. @worldid
-- is the world this map belongs to, @createdby a users.id
-- (the map rows carry a foreign key to it). Re-running
-- replaces version 1 of that world's map.
--
--   mariadb yvontaapi < seed/lighting-demo.sql
--
-- NO_BACKSLASH_ESCAPES keeps the JSON string escapes (the
-- script's \n sequences) literal inside the string below.
SET @worldid := 4;
SET @createdby := 1;
SET SESSION sql_mode = CONCAT(@@SESSION.sql_mode, ',NO_BACKSLASH_ESCAPES');
SET @geometry := '{"bounds":{"max":[25,12,25],"min":[-25,0,-25]},"doors":[],"floors":[{"key":"ground"}],"objects":[{"colour":[120,118,112],"id":"ground","position":[0,-0.1,0],"size":[50,0.2,50],"texture":"stone","type":"box"},{"colour":[200,180,165],"id":"brickwall","label":"brick wall","position":[0,1.5,-8],"size":[10,3,0.4],"texture":"brick","type":"box"},{"colour":[60,62,66],"id":"lamppost","material":"metal","position":[3.5,1.3,-3],"size":[0.12,2.6,0.12],"texture":"metal","type":"box"},{"colour":[120,110,95],"id":"lamp","label":"lamp off","light":{"colour":[255,190,110],"intensity":0,"range":9},"material":"emissive","position":[3.5,2.75,-3],"script":"var on = null;\nfunction onTick(dt) {\n  var t = timeOfDay();\n  var night = (t < 6.5 || t >= 17.5);\n  if (night === on) return;\n  on = night;\n  if (on) {\n    setColour(255, 200, 120);\n    setLight(255, 190, 110, 1.8, 9);\n    setLabel(''lamp on'');\n  } else {\n    setColour(120, 110, 95);\n    setLight(255, 190, 110, 0, 9);\n    setLabel(''lamp off'');\n  }\n}\n","size":[0.28],"type":"sphere"},{"colour":[170,175,182],"id":"metalbox","label":"metal","material":"metal","position":[-3.5,0.6,-3],"size":[1.2,1.2,1.2],"texture":"metal","type":"box"},{"colour":[190,220,238],"id":"glassbox","label":"glass","material":"glass","position":[0,0.9,2.5],"size":[1.8,1.8,1.8],"texture":"glass","type":"box"},{"colour":[255,214,140],"id":"gardenlamp","label":"garden lamp","light":{"colour":[255,200,130],"intensity":1.2,"range":6},"material":"emissive","position":[-6,0.5,4],"size":[0.22],"type":"sphere"}],"rooms":[{"audio":"soft","floor":"ground","key":"garden","max":[25,12,25],"min":[-25,0,-25],"priority":0,"shape":"box"}],"sky":"daynight","spawns":[{"kind":"default","x":0,"y":0,"z":6},{"kind":"visitor","x":0,"y":0,"z":9},{"kind":"clone","x":0,"y":0,"z":-6}],"walls":[]}';
INSERT INTO mapversions
  (worldid, version, status, geometry, geometryhash, draftrevision, createdby, publishedat)
VALUES
  (@worldid, 1, 'published', @geometry, UNHEX(SHA2(@geometry, 256)), 1, @createdby, NOW())
ON DUPLICATE KEY UPDATE
  geometry = VALUES(geometry),
  geometryhash = VALUES(geometryhash),
  status = 'published',
  publishedat = NOW();
