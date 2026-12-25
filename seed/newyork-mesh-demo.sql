-- Subworlds step 5 seed: the mesh demo - a tiny world that
-- shows every new surface in one place. NOT the family
-- home: load it into its own world (a fresh world id of
-- your choosing), not over the family home's map.
--
-- Four objects: the Flatiron prism as a converted mesh
-- (tools/obj2mesh.py on tools/prism.obj) with the brick
-- texture, slowly turning on its script; a water-material
-- plane; a glass box (glass texture + glass material);
-- and an emissive sphere that pulses. The geometry half
-- mirrors the New York map's minimal shape: one open
-- room, no walls, the spawn trio.
--
-- Before running: set the two variables below. @worldid
-- is the world this map belongs to, @createdby a users.id
-- (the map rows carry a foreign key to it). Re-running
-- replaces version 1 of that world's map.
--
--   mariadb yvontaapi < seed/newyork-mesh-demo.sql
--
-- NO_BACKSLASH_ESCAPES keeps the JSON string escapes (the
-- scripts' \" sequences) literal inside the string below.
SET @worldid := 1;
SET @createdby := 1;
SET SESSION sql_mode = CONCAT(@@SESSION.sql_mode, ',NO_BACKSLASH_ESCAPES');
SET @geometry := '{"bounds":{"max":[40,12,40],"min":[-40,0,-40]},"doors":[],"floors":[{"key":"ground"}],"objects":[{"colour":[152,134,114],"id":"flatiron","indices":[0,1,2,3,4,5,6,7,8,6,8,9,10,11,12,10,12,13,14,15,16,14,16,17],"label":"Flatiron","normals":[0.0,-1.0,0.0,0.0,-1.0,0.0,0.0,-1.0,0.0,0.0,1.0,0.0,0.0,1.0,0.0,0.0,1.0,0.0,-1.0,0.0,0.0,-1.0,0.0,0.0,-1.0,0.0,0.0,-1.0,0.0,0.0,0.0,0.0,-1.0,0.0,0.0,-1.0,0.0,0.0,-1.0,0.0,0.0,-1.0,0.6,0.0,0.8,0.6,0.0,0.8,0.6,0.0,0.8,0.6,0.0,0.8],"position":[0,3,-14],"rotation":[0,30,0],"script":"var a = 30;\nfunction onTick(dt) {\n  a = (a + dt * 15) % 360;\n  setRotation(0, a, 0);\n}\n","texture":"brick","type":"mesh","uvs":[0.0,0.0,1.0,1.0,1.0,0.0,0.0,0.0,1.0,1.0,1.0,0.0,0.0,0.0,1.0,0.0,1.0,1.0,0.0,1.0,0.0,0.0,1.0,0.0,1.0,1.0,0.0,1.0,0.0,0.0,1.0,0.0,1.0,1.0,0.0,1.0],"vertices":[-2.0,-3.0,-1.5,-2.0,-3.0,1.5,2.0,-3.0,-1.5,-2.0,3.0,-1.5,-2.0,3.0,1.5,2.0,3.0,-1.5,-2.0,-3.0,-1.5,-2.0,-3.0,1.5,-2.0,3.0,1.5,-2.0,3.0,-1.5,-2.0,-3.0,-1.5,-2.0,3.0,-1.5,2.0,3.0,-1.5,2.0,-3.0,-1.5,2.0,-3.0,-1.5,2.0,3.0,-1.5,-2.0,3.0,1.5,-2.0,-3.0,1.5]},{"colour":[40,110,180],"id":"waterplane","label":"Water","material":"water","position":[-10,0.35,-6],"size":[9,0.3,6],"type":"box"},{"colour":[180,215,235],"id":"glassbox","label":"Glass","material":"glass","position":[9,1.1,-6],"size":[2.2,2.2,2.2],"texture":"glass","type":"box"},{"colour":[255,190,60],"id":"lampball","label":"Lamp","material":"emissive","position":[9,1.0,3],"script":"function onTick(dt) {\n  var b = 0.75 + 0.25 * Math.sin(now() * 2.0);\n  setColour(Math.floor(255 * b), Math.floor(190 * b), Math.floor(60 * b));\n}\n","size":[0.9],"type":"sphere"}],"rooms":[{"audio":"soft","floor":"ground","key":"city","max":[40,12,40],"min":[-40,0,-40],"priority":0,"shape":"box"}],"spawns":[{"kind":"default","x":0,"y":0,"z":6},{"kind":"visitor","x":0,"y":0,"z":9},{"kind":"clone","x":0,"y":0,"z":-6}],"walls":[]}';
INSERT INTO mapversions
  (worldid, version, status, geometry, geometryhash, draftrevision, createdby, publishedat)
VALUES
  (@worldid, 1, 'published', @geometry, UNHEX(SHA2(@geometry, 256)), 1, @createdby, NOW())
ON DUPLICATE KEY UPDATE
  geometry = VALUES(geometry),
  geometryhash = VALUES(geometryhash),
  status = 'published',
  publishedat = NOW();
