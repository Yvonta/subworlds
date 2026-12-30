#!/usr/bin/env python3
"""obj2mesh - turn a Wavefront .obj into a Subworlds mesh object.

AI 3D generators (TRELLIS, Hunyuan3D, TripoSG, ...) export
.obj; a Subworlds map wants the same geometry as one JSON
object in its `objects` array:

    {"type": "mesh", "vertices": [...], "indices": [...],
     "normals": [...], "uvs": [...]}

Usage:
    python3 tools/obj2mesh.py model.obj [--size METRES] [-o out.json]

The vertices are recentred on the bounding box's centre,
because a mesh block's `position` in the map is its centre
and its vertices are relative to it. With --size, the
model is scaled uniformly so its largest dimension becomes
that many metres; without it the .obj's own units are
taken as metres. Normals are included when the .obj has
them (vn), uvs when it has them (vt); without normals the
client computes flat ones, without uvs it uses zeros, so
both are safe to omit. Faces with more than three corners
are triangulated as a fan. The fragment is printed to
stdout (or written to -o); paste it into a map's objects
array and give it an "id", "position" and "colour" there.

Python standard library only.
"""

import argparse
import json
import math
import sys


def parse_obj(text):
    """Returns (positions, texcoords, normals, faces) where a
    face is a list of (v, vt, vn) index tuples, 0-based,
    with vt/vn None when the file does not carry them."""
    positions = []
    texcoords = []
    normals = []
    faces = []

    def resolve(index, count, line):
        # OBJ indices are 1-based; negative counts back from
        # the most recently defined element.
        i = int(index)
        if i > 0:
            resolved = i - 1
        elif i < 0:
            resolved = count + i
        else:
            raise ValueError("index 0 in line: %s" % line)
        if resolved < 0 or resolved >= count:
            raise ValueError("index out of range in line: %s" % line)
        return resolved

    for raw in text.splitlines():
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        parts = line.split()
        keyword = parts[0]
        if keyword == "v":
            positions.append([float(parts[1]), float(parts[2]), float(parts[3])])
        elif keyword == "vt":
            texcoords.append([float(parts[1]), float(parts[2])])
        elif keyword == "vn":
            normals.append([float(parts[1]), float(parts[2]), float(parts[3])])
        elif keyword == "f":
            face = []
            for token in parts[1:]:
                fields = token.split("/")
                v = resolve(fields[0], len(positions), raw)
                vt = None
                vn = None
                if len(fields) > 1 and fields[1] != "":
                    vt = resolve(fields[1], len(texcoords), raw)
                if len(fields) > 2 and fields[2] != "":
                    vn = resolve(fields[2], len(normals), raw)
                face.append((v, vt, vn))
            if len(face) >= 3:
                faces.append(face)
    return positions, texcoords, normals, faces


def convert(positions, texcoords, normals, faces, size):
    """Builds the mesh fragment: deduplicated vertices (a
    position shared by faces with different normals or uvs
    becomes one vertex per combination, as rendering
    needs), fan-triangulated indices, recentred and
    optionally scaled."""
    if not positions:
        raise ValueError("the .obj holds no vertices")
    if not faces:
        raise ValueError("the .obj holds no faces")

    mins = [min(p[i] for p in positions) for i in range(3)]
    maxs = [max(p[i] for p in positions) for i in range(3)]
    centre = [(mins[i] + maxs[i]) / 2.0 for i in range(3)]
    largest = max(maxs[i] - mins[i] for i in range(3))
    scale = 1.0
    if size is not None:
        if largest <= 0:
            raise ValueError("the model has no size to scale")
        scale = size / largest

    have_uvs = bool(texcoords) and all(face[i][1] is not None
                                       for face in faces for i in range(len(face)))
    have_normals = bool(normals) and all(face[i][2] is not None
                                         for face in faces for i in range(len(face)))

    vertices = []
    uvs = []
    out_normals = []
    indices = []
    seen = {}

    def emit(corner):
        key = corner
        if key in seen:
            return seen[key]
        v, vt, vn = corner
        p = positions[v]
        vertices.extend([(p[i] - centre[i]) * scale for i in range(3)])
        if have_uvs:
            t = texcoords[vt]
            uvs.extend([t[0], t[1]])
        if have_normals:
            n = normals[vn]
            length = math.sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2])
            if length > 0:
                out_normals.extend([n[i] / length for i in range(3)])
            else:
                out_normals.extend([0.0, 0.0, 0.0])
        index = len(seen)
        seen[key] = index
        return index

    for face in faces:
        first = emit(face[0])
        previous = emit(face[1])
        for corner in face[2:]:
            current = emit(corner)
            indices.extend([first, previous, current])
            previous = current

    def rounded(values):
        return [round(v, 5) + 0.0 for v in values]  # +0.0 kills -0.0

    fragment = {"type": "mesh"}
    fragment["vertices"] = rounded(vertices)
    fragment["indices"] = indices
    if have_normals:
        fragment["normals"] = rounded(out_normals)
    if have_uvs:
        fragment["uvs"] = rounded(uvs)
    return fragment


def main(argv):
    parser = argparse.ArgumentParser(
        description="Convert a Wavefront .obj to a Subworlds mesh object fragment.")
    parser.add_argument("obj", help="the .obj file to read")
    parser.add_argument("--size", type=float, default=None,
                        help="scale so the largest dimension is this many metres")
    parser.add_argument("-o", "--output", default=None,
                        help="write the fragment here instead of stdout")
    args = parser.parse_args(argv)

    with open(args.obj, "r", encoding="utf-8") as handle:
        text = handle.read()
    try:
        positions, texcoords, normals, faces = parse_obj(text)
        fragment = convert(positions, texcoords, normals, faces, args.size)
    except ValueError as error:
        print("obj2mesh: %s" % error, file=sys.stderr)
        return 1

    rendered = json.dumps(fragment)
    if args.output:
        with open(args.output, "w", encoding="utf-8") as handle:
            handle.write(rendered + "\n")
    else:
        print(rendered)
    print("obj2mesh: %d vertices, %d triangles -> %s"
          % (len(fragment["vertices"]) // 3, len(fragment["indices"]) // 3,
             args.output or "stdout"),
          file=sys.stderr)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
