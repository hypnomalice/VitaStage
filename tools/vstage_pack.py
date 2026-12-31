#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""VitaStage native pre-baked mesh packer (.obj -> .vmsh v1) & inspector."""

from __future__ import annotations
import argparse
import math
from pathlib import Path
import struct
import sys

VSTAGE_MESH_MAGIC = 0x48534D56  # "VMSH"
VSTAGE_MESH_VERSION = 1
HEADER_FMT = "<IIIIIIIIffff"   # 48 bytes
SUBMESH_FMT = "<IIHHffff"      # 28 bytes
VERTEX_FMT = "<ffffffffBBBB"   # 36 bytes (VstageLitVertex)


def align_up(val: int, align: int = 16) -> int:
    return (val + (align - 1)) & ~(align - 1)


def compute_bounds(points: list[tuple[float, float, float]]) -> tuple[float, float, float, float]:
    if not points:
        return (0.0, 0.0, 0.0, 0.0)
    xs = [p[0] for p in points]
    ys = [p[1] for p in points]
    zs = [p[2] for p in points]
    cx = 0.5 * (min(xs) + max(xs))
    cy = 0.5 * (min(ys) + max(ys))
    cz = 0.5 * (min(zs) + max(zs))
    r2 = 0.0
    for x, y, z in points:
        d2 = (x - cx) ** 2 + (y - cy) ** 2 + (z - cz) ** 2
        if d2 > r2:
            r2 = d2
    return (cx, cy, cz, math.sqrt(r2))


def pack_obj(obj_path: Path, out_path: Path, scale: float = 1.0) -> None:
    positions: list[tuple[float, float, float]] = []
    normals: list[tuple[float, float, float]] = []
    uvs: list[tuple[float, float]] = []

    mat_slots: dict[str, int] = {}
    cur_slot = 0
    submesh_tris: dict[int, list[tuple[tuple[int, int, int], ...]]] = {}

    for raw_line in obj_path.read_text(encoding="utf-8", errors="ignore").splitlines():
        line = raw_line.strip()
        if not line or line.startswith("#"):
            continue
        parts = line.split()
        tag = parts[0]
        if tag == "v" and len(parts) >= 4:
            positions.append((float(parts[1]) * scale, float(parts[2]) * scale, float(parts[3]) * scale))
        elif tag == "vn" and len(parts) >= 4:
            normals.append((float(parts[1]), float(parts[2]), float(parts[3])))
        elif tag == "vt" and len(parts) >= 3:
            uvs.append((float(parts[1]), 1.0 - float(parts[2])))
        elif tag == "usemtl" and len(parts) >= 2:
            name = parts[1]
            if name not in mat_slots:
                mat_slots[name] = len(mat_slots)
            cur_slot = mat_slots[name]
        elif tag == "f" and len(parts) >= 4:
            poly = []
            for tok in parts[1:]:
                comps = tok.split("/")
                vi = int(comps[0])
                vi = (vi - 1) if vi > 0 else (len(positions) + vi)
                ti = -1
                if len(comps) > 1 and comps[1]:
                    ti = int(comps[1])
                    ti = (ti - 1) if ti > 0 else (len(uvs) + ti)
                ni = -1
                if len(comps) > 2 and comps[2]:
                    ni = int(comps[2])
                    ni = (ni - 1) if ni > 0 else (len(normals) + ni)
                poly.append((vi, ti, ni))
            bucket = submesh_tris.setdefault(cur_slot, [])
            for k in range(1, len(poly) - 1):
                bucket.append((poly[0], poly[k], poly[k + 1]))

    vertices: list[tuple] = []
    vert_map: dict[tuple, int] = {}
    indices: list[int] = []
    submeshes: list[tuple] = []
    all_pts: list[tuple[float, float, float]] = []

    for slot in sorted(submesh_tris.keys()):
        tris = submesh_tris[slot]
        if not tris:
            continue
        idx_start = len(indices)
        sub_pts: list[tuple[float, float, float]] = []

        for tri in tris:
            p0 = positions[tri[0][0]]
            p1 = positions[tri[1][0]]
            p2 = positions[tri[2][0]]
            # Fallback geometric face normal if OBJ omitted vn
            e1 = (p1[0] - p0[0], p1[1] - p0[1], p1[2] - p0[2])
            e2 = (p2[0] - p0[0], p2[1] - p0[1], p2[2] - p0[2])
            fn = (
                e1[1] * e2[2] - e1[2] * e2[1],
                e1[2] * e2[0] - e1[0] * e2[2],
                e1[0] * e2[1] - e1[1] * e2[0],
            )
            fl = math.sqrt(fn[0] ** 2 + fn[1] ** 2 + fn[2] ** 2) or 1.0
            fn = (fn[0] / fl, fn[1] / fl, fn[2] / fl)

            for vi, ti, ni in tri:
                pos = positions[vi]
                uv = uvs[ti] if 0 <= ti < len(uvs) else (0.0, 0.0)
                nrm = normals[ni] if 0 <= ni < len(normals) else fn
                key = (
                    round(pos[0], 5), round(pos[1], 5), round(pos[2], 5),
                    round(nrm[0], 4), round(nrm[1], 4), round(nrm[2], 4),
                    round(uv[0], 4), round(uv[1], 4),
                )
                idx = vert_map.get(key)
                if idx is None:
                    idx = len(vertices)
                    if idx >= 65535:
                        raise RuntimeError("Mesh exceeds 65535 vertices (split into multiple .vmsh assets)")
                    vert_map[key] = idx
                    vertices.append((pos[0], pos[1], pos[2], nrm[0], nrm[1], nrm[2], uv[0], uv[1], 255, 255, 255, 255))
                indices.append(idx)
                sub_pts.append(pos)
                all_pts.append(pos)

        scx, scy, scz, sr = compute_bounds(sub_pts)
        submeshes.append((idx_start, len(indices) - idx_start, slot, 0, scx, scy, scz, sr))

    cx, cy, cz, radius = compute_bounds(all_pts)

    header_size = struct.calcsize(HEADER_FMT)
    sub_size = struct.calcsize(SUBMESH_FMT) * len(submeshes)
    v_off = align_up(header_size + sub_size, 16)
    v_bytes = len(vertices) * struct.calcsize(VERTEX_FMT)
    i_off = align_up(v_off + v_bytes, 16)
    i_bytes = len(indices) * 2
    total_size = align_up(i_off + i_bytes, 16)

    buf = bytearray(total_size)
    struct.pack_into(
        HEADER_FMT, buf, 0,
        VSTAGE_MESH_MAGIC, VSTAGE_MESH_VERSION,
        len(vertices), len(indices), len(submeshes),
        v_off, i_off, 0,
        cx, cy, cz, radius,
    )
    off = header_size
    for sm in submeshes:
        struct.pack_into(SUBMESH_FMT, buf, off, *sm)
        off += struct.calcsize(SUBMESH_FMT)

    off = v_off
    for v in vertices:
        struct.pack_into(VERTEX_FMT, buf, off, *v)
        off += struct.calcsize(VERTEX_FMT)

    off = i_off
    for idx in indices:
        struct.pack_into("<H", buf, off, idx)
        off += 2

    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_bytes(buf)
    print(f"Packed {obj_path.name} -> {out_path} ({len(vertices)} verts, {len(indices)//3} tris, {len(submeshes)} submeshes, {len(buf)} bytes)")


def inspect_vmsh(path: Path) -> None:
    data = path.read_bytes()
    hdr = struct.unpack_from(HEADER_FMT, data, 0)
    magic, ver, vcnt, icnt, scnt, voff, ioff, flags, cx, cy, cz, r = hdr
    print(f"{path.name}: magic=0x{magic:08X} v{ver} verts={vcnt} tris={icnt//3} submeshes={scnt} bounds=({cx:.2f},{cy:.2f},{cz:.2f} r={r:.2f})")
    off = struct.calcsize(HEADER_FMT)
    for i in range(scnt):
        istart, icount, mslot, sflags, sx, sy, sz, sr = struct.unpack_from(SUBMESH_FMT, data, off)
        off += struct.calcsize(SUBMESH_FMT)
        print(f"  submesh[{i}]: slot={mslot} indices=[{istart}..{istart+icount}) bounds=({sx:.2f},{sy:.2f},{sz:.2f} r={sr:.2f})")


def main() -> int:
    ap = argparse.ArgumentParser(description="VitaStage .vmsh pre-baked mesh packer & inspector")
    sub = ap.add_subparsers(dest="cmd", required=True)

    p_pack = sub.add_parser("pack", help="Convert Wavefront .obj to VitaStage .vmsh")
    p_pack.add_argument("input", type=Path)
    p_pack.add_argument("-o", "--output", type=Path, required=True)
    p_pack.add_argument("--scale", type=float, default=1.0)

    p_ins = sub.add_parser("inspect", help="Inspect a .vmsh binary file")
    p_ins.add_argument("input", type=Path)

    args = ap.parse_args()
    if args.cmd == "pack":
        pack_obj(args.input, args.output, args.scale)
    else:
        inspect_vmsh(args.input)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
