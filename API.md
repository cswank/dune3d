# Dune3D HTTP API Reference

REST API on `http://localhost:8080`. All bodies are JSON. Units are millimeters. All IDs are UUID strings.

## Workflow

```
1. POST /api/new-document          → get workplane UUIDs
2. POST /api/groups/sketch         → create sketch group on a workplane
3. POST /api/entities/line2d (etc) → draw geometry in the sketch
4. POST /api/constraints/...       → constrain the geometry
5. POST /api/solve                 → solve constraints + build solid models
6. POST /api/groups/extrude (etc)  → create 3D operations
7. POST /api/solve                 → solve again after 3D ops
8. POST /api/export/step           → export result
```

Always call `/api/solve` after finishing a batch of entities/constraints or after creating a 3D group. The UI updates in real-time as you make calls.

## Entity Points

Entities have numbered points. When referencing a point on an entity (for constraints), use `{"entity": "uuid", "point": N}`:

| Entity | pt=1 | pt=2 | pt=0 |
|--------|------|------|------|
| Line2D/3D | start | end | the line itself |
| Arc2D | from | to | center |
| Circle2D | center | — | the circle itself |
| Workplane | origin | normal | the plane itself |

For constraints that take two points (H/V, distance, coincident), always specify both `entity1` and `entity2` as point references.

**Shorthand**: Where `EntityAndPoint` is expected, you can pass a plain `"uuid"` string instead of `{"entity":"uuid","point":0}`.

**Line shorthand for H/V constraints**: Pass `entity1` as a plain line UUID string (without `entity2`) and it auto-expands to the line's two endpoints.

## Endpoints

### Document

| Method | Path | Body | Returns |
|--------|------|------|---------|
| GET | `/api/status` | — | `{status, has_documents, current_group}` |
| POST | `/api/new-document` | — | `{document, reference_group, workplane_xy, workplane_yz, workplane_zx}` |
| POST | `/api/save` | `{path?}` | `{status}` |
| GET | `/api/document` | — | `{groups, entities, constraints, current_group}` |
| GET | `/api/groups` | — | `[{uuid, name, type, dof, solve_result, active_wrkpl, ...}]` |
| POST | `/api/set-current-group` | `{group}` | `{status, current_group}` |

### Groups (3D Operations)

All group creation endpoints insert the new group after the current group. Set the current group first.

| Method | Path | Key Body Params |
|--------|------|-----------------|
| POST | `/api/groups/sketch` | `{active_wrkpl?, name?}` |
| POST | `/api/groups/extrude` | `{source_group?, wrkpl?, dvec?, mode?, operation?}` |
| POST | `/api/groups/fillet` | `{radius, edges}` |
| POST | `/api/groups/chamfer` | `{radius, radius2?, edges}` |
| POST | `/api/groups/lathe` | `{source_group?, wrkpl?, origin?, normal?, operation?}` |
| POST | `/api/groups/revolve` | `{source_group?, wrkpl?, origin?, normal?, angle?, operation?}` |
| POST | `/api/groups/linear-array` | `{source_group?, count, dvec?, offset_vec?, operation?}` |
| POST | `/api/groups/polar-array` | `{source_group?, count, center?, delta_angle?, operation?}` |

- `source_group` defaults to current group
- `wrkpl` defaults to current group's active workplane
- `dvec` defaults to workplane normal (for extrude)
- `operation`: `"union"`, `"difference"`, or `"intersection"` (default: `"union"`)
- `mode` (extrude): `"single"`, `"offset"`, or `"offset_symmetric"`
- `edges`: array of integer edge indices (get from solid model)

### Entities

| Method | Path | Body |
|--------|------|------|
| GET | `/api/entities` | query: `?group=uuid` |
| GET | `/api/entities/{uuid}` | — |
| POST | `/api/entities/line2d` | `{group, wrkpl, p1:[x,y], p2:[x,y], construction?}` |
| POST | `/api/entities/line3d` | `{group, p1:[x,y,z], p2:[x,y,z], construction?}` |
| POST | `/api/entities/arc2d` | `{group, wrkpl, from:[x,y], to:[x,y], center:[x,y], construction?}` |
| POST | `/api/entities/circle2d` | `{group, wrkpl, center:[x,y], radius, construction?}` |
| POST | `/api/entities/point2d` | `{group, wrkpl, p:[x,y]}` |
| POST | `/api/entities/bezier2d` | `{group, wrkpl, p1:[x,y], p2:[x,y], c1:[x,y], c2:[x,y], construction?}` |
| DELETE | `/api/entities/{uuid}` | — |

### Constraints

Point references (`EntityAndPoint`) can be `{"entity":"uuid","point":N}` or plain `"uuid"` (defaults to point 0).

| Method | Path | Body |
|--------|------|------|
| GET | `/api/constraints` | query: `?group=uuid` |
| POST | `/api/constraints/coincident` | `{group, entity1, entity2, wrkpl?}` |
| POST | `/api/constraints/distance` | `{group, entity1, entity2, distance, wrkpl?, measurement?}` |
| POST | `/api/constraints/h-distance` | `{group, entity1, distance, wrkpl, entity2?}` |
| POST | `/api/constraints/v-distance` | `{group, entity1, distance, wrkpl, entity2?}` |
| POST | `/api/constraints/horizontal` | `{group, entity1, wrkpl, entity2?}` |
| POST | `/api/constraints/vertical` | `{group, entity1, wrkpl, entity2?}` |
| POST | `/api/constraints/parallel` | `{group, entity1, entity2, wrkpl}` |
| POST | `/api/constraints/perpendicular` | `{group, entity1, entity2, wrkpl}` |
| POST | `/api/constraints/equal-length` | `{group, entity1, entity2, wrkpl}` |
| POST | `/api/constraints/equal-radius` | `{group, entity1, entity2}` |
| POST | `/api/constraints/diameter` | `{group, entity, distance}` |
| POST | `/api/constraints/radius` | `{group, entity, distance}` |
| POST | `/api/constraints/midpoint` | `{group, point, line, wrkpl?}` |
| POST | `/api/constraints/angle` | `{group, entity1, entity2, angle, wrkpl, negative?}` |
| POST | `/api/constraints/point-on-line` | `{group, point, line, wrkpl?}` |
| POST | `/api/constraints/point-on-circle` | `{group, point, circle}` |
| POST | `/api/constraints/arc-line-tangent` | `{group, arc, line}` — arc is `{"entity","point"}` |
| POST | `/api/constraints/arc-arc-tangent` | `{group, arc1, arc2}` — arcs are `{"entity","point"}` |
| POST | `/api/constraints/symmetric-h` | `{group, entity1, entity2, wrkpl}` |
| POST | `/api/constraints/symmetric-v` | `{group, entity1, entity2, wrkpl}` |
| POST | `/api/constraints/symmetric-line` | `{group, entity1, entity2, line, wrkpl}` |
| POST | `/api/constraints/point-line-distance` | `{group, point, line, distance, wrkpl?}` |
| DELETE | `/api/constraints/{uuid}` | — |

**h-distance / v-distance**: If `entity2` is omitted, measures from the workplane origin. Good for pinning a point to an absolute position.

**horizontal / vertical**: Pass a line UUID as `entity1` (string) to constrain the whole line. It auto-expands to the line's two endpoints. Or pass two explicit points as `entity1` + `entity2`.

### Solve & Export

| Method | Path | Body |
|--------|------|------|
| POST | `/api/solve` | — |
| POST | `/api/export/step` | `{path, group?}` |
| POST | `/api/export/stl` | `{path, group?}` |
| POST | `/api/undo` | — |
| POST | `/api/redo` | — |

`/api/solve` returns per-group results: `{groups: [{uuid, name, dof, solve_result, messages}]}`. Check that `dof` is 0 for sketch groups (fully constrained) and `solve_result` is `"okay"`.

For STL export, set the current group to the 3D group first.

---

## Examples

### Example 1: Extruded Rectangle (20mm x 10mm x 5mm)

```bash
# Create document
DOC=$(curl -s -X POST localhost:8080/api/new-document)
XY=$(echo $DOC | jq -r .workplane_xy)

# Create sketch group on XY plane
SK=$(curl -s -X POST localhost:8080/api/groups/sketch \
  -d "{\"active_wrkpl\": \"$XY\"}" | jq -r .uuid)

# Draw rectangle (4 lines)
L1=$(curl -s -X POST localhost:8080/api/entities/line2d \
  -d "{\"group\":\"$SK\",\"wrkpl\":\"$XY\",\"p1\":[0,0],\"p2\":[20,0]}" | jq -r .uuid)
L2=$(curl -s -X POST localhost:8080/api/entities/line2d \
  -d "{\"group\":\"$SK\",\"wrkpl\":\"$XY\",\"p1\":[20,0],\"p2\":[20,10]}" | jq -r .uuid)
L3=$(curl -s -X POST localhost:8080/api/entities/line2d \
  -d "{\"group\":\"$SK\",\"wrkpl\":\"$XY\",\"p1\":[20,10],\"p2\":[0,10]}" | jq -r .uuid)
L4=$(curl -s -X POST localhost:8080/api/entities/line2d \
  -d "{\"group\":\"$SK\",\"wrkpl\":\"$XY\",\"p1\":[0,10],\"p2\":[0,0]}" | jq -r .uuid)

# Close corners with coincident constraints
curl -s -X POST localhost:8080/api/constraints/coincident \
  -d "{\"group\":\"$SK\",\"entity1\":{\"entity\":\"$L1\",\"point\":2},\"entity2\":{\"entity\":\"$L2\",\"point\":1},\"wrkpl\":\"$XY\"}"
curl -s -X POST localhost:8080/api/constraints/coincident \
  -d "{\"group\":\"$SK\",\"entity1\":{\"entity\":\"$L2\",\"point\":2},\"entity2\":{\"entity\":\"$L3\",\"point\":1},\"wrkpl\":\"$XY\"}"
curl -s -X POST localhost:8080/api/constraints/coincident \
  -d "{\"group\":\"$SK\",\"entity1\":{\"entity\":\"$L3\",\"point\":2},\"entity2\":{\"entity\":\"$L4\",\"point\":1},\"wrkpl\":\"$XY\"}"
curl -s -X POST localhost:8080/api/constraints/coincident \
  -d "{\"group\":\"$SK\",\"entity1\":{\"entity\":\"$L4\",\"point\":2},\"entity2\":{\"entity\":\"$L1\",\"point\":1},\"wrkpl\":\"$XY\"}"

# Make lines horizontal/vertical (pass line UUID as string shorthand)
curl -s -X POST localhost:8080/api/constraints/horizontal \
  -d "{\"group\":\"$SK\",\"entity1\":\"$L1\",\"wrkpl\":\"$XY\"}"
curl -s -X POST localhost:8080/api/constraints/vertical \
  -d "{\"group\":\"$SK\",\"entity1\":\"$L2\",\"wrkpl\":\"$XY\"}"
curl -s -X POST localhost:8080/api/constraints/horizontal \
  -d "{\"group\":\"$SK\",\"entity1\":\"$L3\",\"wrkpl\":\"$XY\"}"
curl -s -X POST localhost:8080/api/constraints/vertical \
  -d "{\"group\":\"$SK\",\"entity1\":\"$L4\",\"wrkpl\":\"$XY\"}"

# Set dimensions (20mm width, 10mm height)
curl -s -X POST localhost:8080/api/constraints/distance \
  -d "{\"group\":\"$SK\",\"entity1\":{\"entity\":\"$L1\",\"point\":1},\"entity2\":{\"entity\":\"$L1\",\"point\":2},\"distance\":20,\"wrkpl\":\"$XY\"}"
curl -s -X POST localhost:8080/api/constraints/distance \
  -d "{\"group\":\"$SK\",\"entity1\":{\"entity\":\"$L2\",\"point\":1},\"entity2\":{\"entity\":\"$L2\",\"point\":2},\"distance\":10,\"wrkpl\":\"$XY\"}"

# Pin bottom-left corner to origin
curl -s -X POST localhost:8080/api/constraints/h-distance \
  -d "{\"group\":\"$SK\",\"entity1\":{\"entity\":\"$L1\",\"point\":1},\"distance\":0,\"wrkpl\":\"$XY\"}"
curl -s -X POST localhost:8080/api/constraints/v-distance \
  -d "{\"group\":\"$SK\",\"entity1\":{\"entity\":\"$L1\",\"point\":1},\"distance\":0,\"wrkpl\":\"$XY\"}"

# Solve — all groups should be DOF=0
curl -s -X POST localhost:8080/api/solve

# Set current group to sketch, then extrude 5mm in Z
curl -s -X POST localhost:8080/api/set-current-group -d "{\"group\":\"$SK\"}"
EXT=$(curl -s -X POST localhost:8080/api/groups/extrude \
  -d "{\"source_group\":\"$SK\",\"wrkpl\":\"$XY\",\"dvec\":[0,0,5]}" | jq -r .uuid)

# Solve and export
curl -s -X POST localhost:8080/api/solve
curl -s -X POST localhost:8080/api/export/step -d '{"path":"/tmp/box.step"}'
curl -s -X POST localhost:8080/api/set-current-group -d "{\"group\":\"$EXT\"}"
curl -s -X POST localhost:8080/api/export/stl -d '{"path":"/tmp/box.stl"}'
```

### Example 2: Cylinder (circle sketch + extrude)

```bash
DOC=$(curl -s -X POST localhost:8080/api/new-document)
XY=$(echo $DOC | jq -r .workplane_xy)

# Sketch with circle
SK=$(curl -s -X POST localhost:8080/api/groups/sketch \
  -d "{\"active_wrkpl\":\"$XY\"}" | jq -r .uuid)
curl -s -X POST localhost:8080/api/entities/circle2d \
  -d "{\"group\":\"$SK\",\"wrkpl\":\"$XY\",\"center\":[0,0],\"radius\":5}"

# Constrain radius to exactly 5mm
CIRCLE=$(curl -s localhost:8080/api/entities?group=$SK | jq -r '.[0].uuid')
curl -s -X POST localhost:8080/api/constraints/radius \
  -d "{\"group\":\"$SK\",\"entity\":\"$CIRCLE\",\"distance\":5}"

curl -s -X POST localhost:8080/api/solve

# Extrude 15mm
curl -s -X POST localhost:8080/api/set-current-group -d "{\"group\":\"$SK\"}"
curl -s -X POST localhost:8080/api/groups/extrude \
  -d "{\"source_group\":\"$SK\",\"wrkpl\":\"$XY\",\"dvec\":[0,0,15]}"
curl -s -X POST localhost:8080/api/solve
curl -s -X POST localhost:8080/api/export/step -d '{"path":"/tmp/cylinder.step"}'
```

### Example 3: Plate with Hole (union + difference)

```bash
DOC=$(curl -s -X POST localhost:8080/api/new-document)
XY=$(echo $DOC | jq -r .workplane_xy)

# First sketch: outer rectangle
SK1=$(curl -s -X POST localhost:8080/api/groups/sketch \
  -d "{\"active_wrkpl\":\"$XY\"}" | jq -r .uuid)
# ... (draw rectangle as in Example 1, 40mm x 30mm centered at origin) ...

curl -s -X POST localhost:8080/api/solve

# Extrude plate 3mm
curl -s -X POST localhost:8080/api/set-current-group -d "{\"group\":\"$SK1\"}"
EXT=$(curl -s -X POST localhost:8080/api/groups/extrude \
  -d "{\"source_group\":\"$SK1\",\"wrkpl\":\"$XY\",\"dvec\":[0,0,3]}" | jq -r .uuid)
curl -s -X POST localhost:8080/api/solve

# Second sketch: hole circle (on same XY plane, after the extrude)
curl -s -X POST localhost:8080/api/set-current-group -d "{\"group\":\"$EXT\"}"
SK2=$(curl -s -X POST localhost:8080/api/groups/sketch \
  -d "{\"active_wrkpl\":\"$XY\"}" | jq -r .uuid)
curl -s -X POST localhost:8080/api/entities/circle2d \
  -d "{\"group\":\"$SK2\",\"wrkpl\":\"$XY\",\"center\":[0,0],\"radius\":5}"
curl -s -X POST localhost:8080/api/solve

# Extrude hole as difference (cuts through the plate)
curl -s -X POST localhost:8080/api/set-current-group -d "{\"group\":\"$SK2\"}"
curl -s -X POST localhost:8080/api/groups/extrude \
  -d "{\"source_group\":\"$SK2\",\"wrkpl\":\"$XY\",\"dvec\":[0,0,3],\"operation\":\"difference\"}"
curl -s -X POST localhost:8080/api/solve
curl -s -X POST localhost:8080/api/export/step -d '{"path":"/tmp/plate_with_hole.step"}'
```

## Key Rules

1. **Always solve** after creating entities/constraints and after creating 3D groups.
2. **Set current group** before creating a new group — the new group is inserted after the current one.
3. **Extrude source_group** must contain closed 2D geometry (connected loops of lines/arcs).
4. **DOF=0** means the sketch is fully constrained. Add constraints until DOF reaches 0.
5. **Entity coordinates** are approximate initial positions — the solver moves them to satisfy constraints.
6. **Close your loops** — every endpoint of a line/arc must be coincident with another endpoint to form a closed profile for extrusion.
7. **H/V constraints** constrain two points to have the same Y (horizontal) or X (vertical) coordinate. Pass a line UUID to constrain its endpoints, or pass two explicit points.
8. **h-distance / v-distance** with no `entity2` measures from the workplane origin — use this to pin points to absolute positions.
