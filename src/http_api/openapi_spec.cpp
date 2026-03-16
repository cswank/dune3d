#include "openapi_spec.hpp"
#include "nlohmann/json.hpp"

namespace dune3d {
using json = nlohmann::json;

static json entity_and_point_schema()
{
    return {{"oneOf",
             {{{"type", "string"}, {"description", "UUID string — shorthand for {entity: UUID, point: 0}"}},
              {{"type", "object"},
               {"required", {"entity", "point"}},
               {"properties",
                {{"entity", {{"type", "string"}, {"format", "uuid"}}},
                 {"point", {{"type", "integer"}, {"description", "Point index (0=entity itself, 1-4=named points)"}}}}}
              }}}};
}

static json uuid_schema()
{
    return {{"type", "string"}, {"format", "uuid"}};
}

static json vec2_schema()
{
    return {{"type", "array"}, {"items", {{"type", "number"}}}, {"minItems", 2}, {"maxItems", 2}};
}

static json vec3_schema()
{
    return {{"type", "array"}, {"items", {{"type", "number"}}}, {"minItems", 3}, {"maxItems", 3}};
}

static json operation_schema()
{
    return {{"type", "string"}, {"enum", {"union", "difference", "intersection"}}, {"default", "union"}};
}

static json error_response()
{
    return {{"description", "Error"},
            {"content",
             {{"application/json",
               {{"schema",
                 {{"type", "object"}, {"properties", {{"error", {{"type", "string"}}}}}}}}}}}};
}

static json ok_response(const std::string &desc, json schema)
{
    return {{"description", desc},
            {"content", {{"application/json", {{"schema", schema}}}}}};
}

static json json_request_body(json schema)
{
    return {{"required", true}, {"content", {{"application/json", {{"schema", schema}}}}}};
}

static const char *api_description = R"(# Dune3D HTTP API

REST API for the Dune3D parametric 3D CAD application. All bodies are JSON. Units are millimeters. All IDs are UUID strings.

## Workflow

1. `POST /api/new-document` → get workplane UUIDs
2. `POST /api/groups/sketch` → create sketch group on a workplane
3. `POST /api/entities/line2d` (etc.) → draw geometry in the sketch
4. `POST /api/constraints/...` → constrain the geometry
5. `POST /api/solve` → solve constraints + build solid models
6. `POST /api/groups/extrude` (etc.) → create 3D operations
7. `POST /api/solve` → solve again after 3D ops
8. `POST /api/export/step` → export result

## Entity Points

Entities have numbered points used for constraint references:

| Entity | pt1 | pt2 | pt0 |
|--------|-----|-----|-----|
| Line2D / Line3D | start | end | the line itself |
| Arc2D | from | to | center |
| Circle2D | center | — | the circle itself |
| Workplane | origin | normal | the plane itself |

## EntityAndPoint Shorthand

Where `EntityAndPoint` is expected you can pass a plain UUID string instead of `{"entity":"uuid","point":0}` — the point defaults to 0.

**Line shorthand for H/V constraints**: Pass `entity1` as a plain line UUID string (without `entity2`) and it auto-expands to the line's two endpoints.

## Critical Gotchas

- **Cross-group constraint references are silently ignored.** All entities referenced in a constraint MUST belong to the same group as the constraint. The solver will not report an error — it will simply ignore the constraint.
- **No PATCH for entities.** To reposition an entity, DELETE it and recreate it at the new coordinates. The solver preserves positions of unconstrained DOF, so create entities at the desired approximate coordinates.
- **Workplane 2D↔3D mapping** uses a quaternion not exposed by the API. Compare an entity's `.p1` (2D local coords) vs `.points["1"]` (3D world coords) to determine if the workplane axes are aligned with world axes.
- **Rectangle pattern**: 4 coincident + 1 horizontal + 1 vertical + 1 parallel + 2 perpendicular constraints + distance constraints for each dimension. The 4th H/V constraint is redundant in a closed loop — do NOT add it or the solver will report redundancy.
- **Construction lines (Line3D)** have 6 DOF. Prefer 2D lines in a workplane for reference geometry.
- **Always call `/api/solve`** after batches of entity/constraint changes and after creating 3D groups.
- **Set current group** before creating new groups — new groups are inserted after the current group.
- **h-distance / v-distance without entity2** measures from the workplane origin. Use this to pin points to absolute positions.
- **Entity DELETE cascades** to all constraints that reference the deleted entity.

## Common Patterns

### Rectangle
1. Create 4 Line2D entities forming a loop
2. Add 4 coincident constraints to close corners (L1.pt2↔L2.pt1, L2.pt2↔L3.pt1, etc.)
3. Add horizontal constraint on L1, vertical on L2, parallel(L1,L3), perpendicular(L1,L2), perpendicular(L1,L4)
4. Add distance constraints for width and height
5. Pin one corner with h-distance + v-distance from origin

### Circle with Radius
1. Create Circle2D entity at desired center
2. Add radius constraint with the desired distance value

### Positioned Geometry
Use h-distance and v-distance constraints (without entity2) to pin a point's absolute X and Y position relative to the workplane origin.
)";

nlohmann::json get_openapi_spec()
{
    json spec;
    spec["openapi"] = "3.0.0";
    spec["info"] = {
            {"title", "Dune3D HTTP API"},
            {"version", "1.0.0"},
            {"description", api_description},
    };
    spec["servers"] = {{{"url", "http://localhost:8080"}}};

    // Component schemas
    json &schemas = spec["components"]["schemas"];
    schemas["EntityAndPoint"] = entity_and_point_schema();
    schemas["Vec2"] = vec2_schema();
    schemas["Vec3"] = vec3_schema();
    schemas["UUID"] = uuid_schema();
    schemas["Operation"] = operation_schema();
    schemas["GroupInfo"] = {
            {"type", "object"},
            {"properties",
             {{"uuid", uuid_schema()},
              {"name", {{"type", "string"}}},
              {"type", {{"type", "string"}}},
              {"dof", {{"type", "integer"}}},
              {"solve_result", {{"type", "string"}}},
              {"active_wrkpl", uuid_schema()},
              {"source_group", uuid_schema()},
              {"operation", operation_schema()}}},
    };
    schemas["EntityInfo"] = {
            {"type", "object"},
            {"properties",
             {{"uuid", uuid_schema()},
              {"type", {{"type", "string"}}},
              {"group", uuid_schema()},
              {"construction", {{"type", "boolean"}}},
              {"points", {{"type", "object"}, {"additionalProperties", vec3_schema()}}}}},
    };
    schemas["ConstraintInfo"] = {
            {"type", "object"},
            {"properties",
             {{"uuid", uuid_schema()},
              {"type", {{"type", "string"}}},
              {"group", uuid_schema()},
              {"data", {{"type", "object"}}}}},
    };
    schemas["SolveResult"] = {
            {"type", "object"},
            {"properties",
             {{"groups",
               {{"type", "array"},
                {"items",
                 {{"type", "object"},
                  {"properties",
                   {{"uuid", uuid_schema()},
                    {"name", {{"type", "string"}}},
                    {"dof", {{"type", "integer"}}},
                    {"solve_result", {{"type", "string"}, {"enum", {"okay", "didnt_converge", "redundant_okay", "redundant_didnt_converge", "too_many_unknowns"}}}},
                    {"messages", {{"type", "array"}, {"items", {{"type", "string"}}}}}}}}}}}}},
    };

    json &paths = spec["paths"];

    // ==================== STATUS ====================
    paths["/api/status"]["get"] = {
            {"operationId", "getStatus"},
            {"summary", "Get application status"},
            {"description", "Returns whether a document is open and the current group."},
            {"responses",
             {{"200",
               ok_response("Status info",
                           {{"type", "object"},
                            {"properties",
                             {{"status", {{"type", "string"}}},
                              {"app", {{"type", "string"}}},
                              {"has_documents", {{"type", "boolean"}}},
                              {"current_group", uuid_schema()}}}})}}},
    };

    // ==================== DOCUMENT ====================
    paths["/api/new-document"]["post"] = {
            {"operationId", "newDocument"},
            {"summary", "Create a new empty document"},
            {"description", "Creates a new document with a reference group containing XY, YZ, and ZX workplanes."},
            {"responses",
             {{"200",
               ok_response("New document info",
                           {{"type", "object"},
                            {"properties",
                             {{"document", uuid_schema()},
                              {"reference_group", uuid_schema()},
                              {"workplane_xy", uuid_schema()},
                              {"workplane_yz", uuid_schema()},
                              {"workplane_zx", uuid_schema()}}}})}}},
    };

    paths["/api/save"]["post"] = {
            {"operationId", "saveDocument"},
            {"summary", "Save the current document"},
            {"description", "Save to the current path, or provide a path to save-as."},
            {"requestBody",
             json_request_body({{"type", "object"}, {"properties", {{"path", {{"type", "string"}, {"description", "File path to save to"}}}}}})},
            {"responses", {{"200", ok_response("Save result", {{"type", "object"}, {"properties", {{"status", {{"type", "string"}}}}}})}}},
    };

    paths["/api/document"]["get"] = {
            {"operationId", "getDocument"},
            {"summary", "Get full document state"},
            {"description", "Returns all groups, entities, constraints, and the current group."},
            {"responses",
             {{"200",
               ok_response("Document state",
                           {{"type", "object"},
                            {"properties",
                             {{"groups", {{"type", "array"}, {"items", {{"$ref", "#/components/schemas/GroupInfo"}}}}},
                              {"entities", {{"type", "array"}, {"items", {{"$ref", "#/components/schemas/EntityInfo"}}}}},
                              {"constraints", {{"type", "array"}, {"items", {{"$ref", "#/components/schemas/ConstraintInfo"}}}}},
                              {"current_group", uuid_schema()}}}})}}},
    };

    paths["/api/groups"]["get"] = {
            {"operationId", "listGroups"},
            {"summary", "List all groups"},
            {"description", "Returns an array of all groups in document order."},
            {"responses",
             {{"200", ok_response("Group list", {{"type", "array"}, {"items", {{"$ref", "#/components/schemas/GroupInfo"}}}})}}},
    };

    paths["/api/set-current-group"]["post"] = {
            {"operationId", "setCurrentGroup"},
            {"summary", "Set the current (active) group"},
            {"description", "New groups are inserted after the current group. Set this before creating groups."},
            {"requestBody",
             json_request_body(
                     {{"type", "object"}, {"required", {"group"}}, {"properties", {{"group", uuid_schema()}}}})},
            {"responses",
             {{"200",
               ok_response("Updated current group",
                           {{"type", "object"},
                            {"properties", {{"status", {{"type", "string"}}}, {"current_group", uuid_schema()}}}})}}},
    };

    // ==================== GROUPS ====================
    paths["/api/groups/sketch"]["post"] = {
            {"operationId", "createSketchGroup"},
            {"summary", "Create a sketch group"},
            {"description", "Creates a new sketch group. Defaults to the current group's active workplane."},
            {"requestBody",
             json_request_body(
                     {{"type", "object"},
                      {"properties",
                       {{"active_wrkpl", {{"allOf", {{{"$ref", "#/components/schemas/UUID"}}}}, {"description", "Workplane UUID to sketch on"}}},
                        {"name", {{"type", "string"}}}}}})},
            {"responses",
             {{"200", ok_response("Created group", {{"$ref", "#/components/schemas/GroupInfo"}})},
              {"400", error_response()}}},
    };

    paths["/api/groups/extrude"]["post"] = {
            {"operationId", "createExtrudeGroup"},
            {"summary", "Create an extrude group"},
            {"description", "Extrudes a sketch profile along a direction vector. source_group must contain closed 2D geometry."},
            {"requestBody",
             json_request_body(
                     {{"type", "object"},
                      {"properties",
                       {{"source_group", {{"allOf", {{{"$ref", "#/components/schemas/UUID"}}}}, {"description", "Group to extrude (default: current group)"}}},
                        {"wrkpl", {{"allOf", {{{"$ref", "#/components/schemas/UUID"}}}}, {"description", "Workplane (default: current group's active workplane)"}}},
                        {"dvec", {{"allOf", {{{"$ref", "#/components/schemas/Vec3"}}}}, {"description", "Direction vector [x,y,z] in mm (default: workplane normal)"}}},
                        {"mode", {{"type", "string"}, {"enum", {"single", "offset", "offset_symmetric"}}, {"default", "single"}}},
                        {"operation", {{"$ref", "#/components/schemas/Operation"}}},
                        {"name", {{"type", "string"}}}}}})},
            {"responses",
             {{"200", ok_response("Created group", {{"$ref", "#/components/schemas/GroupInfo"}})},
              {"400", error_response()}}},
    };

    paths["/api/groups/fillet"]["post"] = {
            {"operationId", "createFilletGroup"},
            {"summary", "Create a fillet group"},
            {"description", "Rounds edges of the solid model."},
            {"requestBody",
             json_request_body(
                     {{"type", "object"},
                      {"required", {"radius", "edges"}},
                      {"properties",
                       {{"radius", {{"type", "number"}, {"description", "Fillet radius in mm"}}},
                        {"edges", {{"type", "array"}, {"items", {{"type", "integer"}}}, {"description", "Edge indices from solid model"}}},
                        {"name", {{"type", "string"}}}}}})},
            {"responses",
             {{"200", ok_response("Created group", {{"$ref", "#/components/schemas/GroupInfo"}})},
              {"400", error_response()}}},
    };

    paths["/api/groups/chamfer"]["post"] = {
            {"operationId", "createChamferGroup"},
            {"summary", "Create a chamfer group"},
            {"description", "Bevels edges of the solid model."},
            {"requestBody",
             json_request_body(
                     {{"type", "object"},
                      {"required", {"radius", "edges"}},
                      {"properties",
                       {{"radius", {{"type", "number"}, {"description", "Chamfer distance in mm"}}},
                        {"radius2", {{"type", "number"}, {"description", "Second chamfer distance (asymmetric chamfer)"}}},
                        {"edges", {{"type", "array"}, {"items", {{"type", "integer"}}}, {"description", "Edge indices from solid model"}}},
                        {"name", {{"type", "string"}}}}}})},
            {"responses",
             {{"200", ok_response("Created group", {{"$ref", "#/components/schemas/GroupInfo"}})},
              {"400", error_response()}}},
    };

    paths["/api/groups/lathe"]["post"] = {
            {"operationId", "createLatheGroup"},
            {"summary", "Create a lathe (360° revolve) group"},
            {"description", "Revolves a sketch profile 360° around an axis."},
            {"requestBody",
             json_request_body(
                     {{"type", "object"},
                      {"properties",
                       {{"source_group", {{"allOf", {{{"$ref", "#/components/schemas/UUID"}}}}, {"description", "Group to revolve (default: current group)"}}},
                        {"wrkpl", {{"allOf", {{{"$ref", "#/components/schemas/UUID"}}}}, {"description", "Workplane"}}},
                        {"origin", {{"allOf", {{{"$ref", "#/components/schemas/Vec3"}}}}, {"description", "Axis origin point"}}},
                        {"normal", {{"allOf", {{{"$ref", "#/components/schemas/Vec3"}}}}, {"description", "Axis direction vector"}}},
                        {"operation", {{"$ref", "#/components/schemas/Operation"}}},
                        {"name", {{"type", "string"}}}}}})},
            {"responses",
             {{"200", ok_response("Created group", {{"$ref", "#/components/schemas/GroupInfo"}})},
              {"400", error_response()}}},
    };

    paths["/api/groups/revolve"]["post"] = {
            {"operationId", "createRevolveGroup"},
            {"summary", "Create a revolve group"},
            {"description", "Revolves a sketch profile by a specified angle around an axis."},
            {"requestBody",
             json_request_body(
                     {{"type", "object"},
                      {"properties",
                       {{"source_group", {{"allOf", {{{"$ref", "#/components/schemas/UUID"}}}}, {"description", "Group to revolve (default: current group)"}}},
                        {"wrkpl", {{"allOf", {{{"$ref", "#/components/schemas/UUID"}}}}, {"description", "Workplane"}}},
                        {"origin", {{"allOf", {{{"$ref", "#/components/schemas/Vec3"}}}}, {"description", "Axis origin point"}}},
                        {"normal", {{"allOf", {{{"$ref", "#/components/schemas/Vec3"}}}}, {"description", "Axis direction vector"}}},
                        {"angle", {{"type", "number"}, {"description", "Revolve angle in degrees"}}},
                        {"operation", {{"$ref", "#/components/schemas/Operation"}}},
                        {"name", {{"type", "string"}}}}}})},
            {"responses",
             {{"200", ok_response("Created group", {{"$ref", "#/components/schemas/GroupInfo"}})},
              {"400", error_response()}}},
    };

    paths["/api/groups/linear-array"]["post"] = {
            {"operationId", "createLinearArrayGroup"},
            {"summary", "Create a linear array group"},
            {"description", "Repeats geometry in a linear pattern."},
            {"requestBody",
             json_request_body(
                     {{"type", "object"},
                      {"required", {"count"}},
                      {"properties",
                       {{"source_group", {{"allOf", {{{"$ref", "#/components/schemas/UUID"}}}}, {"description", "Group to array (default: current group)"}}},
                        {"count", {{"type", "integer"}, {"description", "Number of copies"}}},
                        {"dvec", {{"allOf", {{{"$ref", "#/components/schemas/Vec3"}}}}, {"description", "Spacing vector"}}},
                        {"offset_vec", {{"allOf", {{{"$ref", "#/components/schemas/Vec3"}}}}, {"description", "Offset vector"}}},
                        {"operation", {{"$ref", "#/components/schemas/Operation"}}},
                        {"name", {{"type", "string"}}}}}})},
            {"responses",
             {{"200", ok_response("Created group", {{"$ref", "#/components/schemas/GroupInfo"}})},
              {"400", error_response()}}},
    };

    paths["/api/groups/polar-array"]["post"] = {
            {"operationId", "createPolarArrayGroup"},
            {"summary", "Create a polar array group"},
            {"description", "Repeats geometry in a circular pattern."},
            {"requestBody",
             json_request_body(
                     {{"type", "object"},
                      {"required", {"count"}},
                      {"properties",
                       {{"source_group", {{"allOf", {{{"$ref", "#/components/schemas/UUID"}}}}, {"description", "Group to array (default: current group)"}}},
                        {"count", {{"type", "integer"}, {"description", "Number of copies"}}},
                        {"center", {{"allOf", {{{"$ref", "#/components/schemas/Vec3"}}}}, {"description", "Center point of rotation"}}},
                        {"delta_angle", {{"type", "number"}, {"description", "Angle between copies in degrees"}}},
                        {"operation", {{"$ref", "#/components/schemas/Operation"}}},
                        {"name", {{"type", "string"}}}}}})},
            {"responses",
             {{"200", ok_response("Created group", {{"$ref", "#/components/schemas/GroupInfo"}})},
              {"400", error_response()}}},
    };

    // ==================== ENTITIES ====================
    paths["/api/entities"]["get"] = {
            {"operationId", "listEntities"},
            {"summary", "List entities"},
            {"description", "List all entities, optionally filtered by group."},
            {"parameters",
             {{{"name", "group"}, {"in", "query"}, {"required", false}, {"schema", uuid_schema()}, {"description", "Filter by group UUID"}}}},
            {"responses",
             {{"200", ok_response("Entity list", {{"type", "array"}, {"items", {{"$ref", "#/components/schemas/EntityInfo"}}}})}}},
    };

    paths["/api/entities/{uuid}"]["get"] = {
            {"operationId", "getEntity"},
            {"summary", "Get a single entity"},
            {"description", "Returns full details for one entity."},
            {"parameters",
             {{{"name", "uuid"}, {"in", "path"}, {"required", true}, {"schema", uuid_schema()}}}},
            {"responses",
             {{"200", ok_response("Entity details", {{"$ref", "#/components/schemas/EntityInfo"}})},
              {"404", error_response()}}},
    };

    paths["/api/entities/{uuid}"]["delete"] = {
            {"operationId", "deleteEntity"},
            {"summary", "Delete an entity"},
            {"description", "Deletes the entity and all constraints that reference it."},
            {"parameters",
             {{{"name", "uuid"}, {"in", "path"}, {"required", true}, {"schema", uuid_schema()}}}},
            {"responses",
             {{"200", ok_response("Delete result", {{"type", "object"}, {"properties", {{"status", {{"type", "string"}}}}}})},
              {"404", error_response()}}},
    };

    // Entity creation endpoints
    auto entity2d_props = [&](json extra_props) {
        json props = {
                {"group", {{"allOf", {{{"$ref", "#/components/schemas/UUID"}}}}, {"description", "Group UUID this entity belongs to"}}},
                {"wrkpl", {{"allOf", {{{"$ref", "#/components/schemas/UUID"}}}}, {"description", "Workplane UUID"}}},
                {"construction", {{"type", "boolean"}, {"default", false}, {"description", "Whether this is a construction entity"}}},
        };
        for (auto &[k, v] : extra_props.items())
            props[k] = v;
        return json{{"type", "object"}, {"required", {"group", "wrkpl"}}, {"properties", props}};
    };

    paths["/api/entities/line2d"]["post"] = {
            {"operationId", "createLine2D"},
            {"summary", "Create a 2D line"},
            {"description", "Creates a line in a workplane. pt1=start, pt2=end."},
            {"requestBody",
             json_request_body(entity2d_props(
                     {{"p1", {{"allOf", {{{"$ref", "#/components/schemas/Vec2"}}}}, {"description", "Start point [x,y]"}}},
                      {"p2", {{"allOf", {{{"$ref", "#/components/schemas/Vec2"}}}}, {"description", "End point [x,y]"}}}}))},
            {"responses",
             {{"200", ok_response("Created entity", {{"$ref", "#/components/schemas/EntityInfo"}})},
              {"400", error_response()}}},
    };

    paths["/api/entities/line3d"]["post"] = {
            {"operationId", "createLine3D"},
            {"summary", "Create a 3D line"},
            {"description", "Creates a line in 3D space. Has 6 DOF — prefer 2D lines in a workplane."},
            {"requestBody",
             json_request_body(
                     {{"type", "object"},
                      {"required", {"group"}},
                      {"properties",
                       {{"group", {{"allOf", {{{"$ref", "#/components/schemas/UUID"}}}}, {"description", "Group UUID"}}},
                        {"p1", {{"allOf", {{{"$ref", "#/components/schemas/Vec3"}}}}, {"description", "Start point [x,y,z]"}}},
                        {"p2", {{"allOf", {{{"$ref", "#/components/schemas/Vec3"}}}}, {"description", "End point [x,y,z]"}}},
                        {"construction", {{"type", "boolean"}, {"default", false}}}}}})},
            {"responses",
             {{"200", ok_response("Created entity", {{"$ref", "#/components/schemas/EntityInfo"}})},
              {"400", error_response()}}},
    };

    paths["/api/entities/arc2d"]["post"] = {
            {"operationId", "createArc2D"},
            {"summary", "Create a 2D arc"},
            {"description", "Creates an arc in a workplane. pt1=from, pt2=to, pt0=center."},
            {"requestBody",
             json_request_body(entity2d_props(
                     {{"from", {{"allOf", {{{"$ref", "#/components/schemas/Vec2"}}}}, {"description", "Start point [x,y]"}}},
                      {"to", {{"allOf", {{{"$ref", "#/components/schemas/Vec2"}}}}, {"description", "End point [x,y]"}}},
                      {"center", {{"allOf", {{{"$ref", "#/components/schemas/Vec2"}}}}, {"description", "Center point [x,y]"}}}}))},
            {"responses",
             {{"200", ok_response("Created entity", {{"$ref", "#/components/schemas/EntityInfo"}})},
              {"400", error_response()}}},
    };

    paths["/api/entities/circle2d"]["post"] = {
            {"operationId", "createCircle2D"},
            {"summary", "Create a 2D circle"},
            {"description", "Creates a circle in a workplane. pt1=center."},
            {"requestBody",
             json_request_body(entity2d_props(
                     {{"center", {{"allOf", {{{"$ref", "#/components/schemas/Vec2"}}}}, {"description", "Center point [x,y]"}}},
                      {"radius", {{"type", "number"}, {"description", "Initial radius in mm"}}}}))},
            {"responses",
             {{"200", ok_response("Created entity", {{"$ref", "#/components/schemas/EntityInfo"}})},
              {"400", error_response()}}},
    };

    paths["/api/entities/point2d"]["post"] = {
            {"operationId", "createPoint2D"},
            {"summary", "Create a 2D point"},
            {"description", "Creates a point in a workplane."},
            {"requestBody",
             json_request_body(entity2d_props(
                     {{"p", {{"allOf", {{{"$ref", "#/components/schemas/Vec2"}}}}, {"description", "Position [x,y]"}}}}))},
            {"responses",
             {{"200", ok_response("Created entity", {{"$ref", "#/components/schemas/EntityInfo"}})},
              {"400", error_response()}}},
    };

    paths["/api/entities/bezier2d"]["post"] = {
            {"operationId", "createBezier2D"},
            {"summary", "Create a 2D cubic Bezier curve"},
            {"description", "Creates a cubic Bezier curve in a workplane."},
            {"requestBody",
             json_request_body(entity2d_props(
                     {{"p1", {{"allOf", {{{"$ref", "#/components/schemas/Vec2"}}}}, {"description", "Start point [x,y]"}}},
                      {"p2", {{"allOf", {{{"$ref", "#/components/schemas/Vec2"}}}}, {"description", "End point [x,y]"}}},
                      {"c1", {{"allOf", {{{"$ref", "#/components/schemas/Vec2"}}}}, {"description", "Control point 1 [x,y]"}}},
                      {"c2", {{"allOf", {{{"$ref", "#/components/schemas/Vec2"}}}}, {"description", "Control point 2 [x,y]"}}}}))},
            {"responses",
             {{"200", ok_response("Created entity", {{"$ref", "#/components/schemas/EntityInfo"}})},
              {"400", error_response()}}},
    };

    // ==================== CONSTRAINTS ====================
    paths["/api/constraints"]["get"] = {
            {"operationId", "listConstraints"},
            {"summary", "List constraints"},
            {"description", "List all constraints, optionally filtered by group."},
            {"parameters",
             {{{"name", "group"}, {"in", "query"}, {"required", false}, {"schema", uuid_schema()}, {"description", "Filter by group UUID"}}}},
            {"responses",
             {{"200", ok_response("Constraint list", {{"type", "array"}, {"items", {{"$ref", "#/components/schemas/ConstraintInfo"}}}})}}},
    };

    // Helper for constraint creation endpoints
    auto constraint_path = [&](const std::string &name, const std::string &op_id, const std::string &summary,
                               const std::string &desc, json props, json required_fields = json::array()) {
        required_fields.push_back("group");
        props["group"] = {{"allOf", {{{"$ref", "#/components/schemas/UUID"}}}}, {"description", "Group UUID"}};
        paths["/api/constraints/" + name]["post"] = {
                {"operationId", op_id},
                {"summary", summary},
                {"description", desc},
                {"requestBody",
                 json_request_body({{"type", "object"}, {"required", required_fields}, {"properties", props}})},
                {"responses",
                 {{"200", ok_response("Created constraint", {{"$ref", "#/components/schemas/ConstraintInfo"}})},
                  {"400", error_response()}}},
        };
    };

    json ep_schema = {{"$ref", "#/components/schemas/EntityAndPoint"}};
    json wrkpl_prop = {{"allOf", {{{"$ref", "#/components/schemas/UUID"}}}}, {"description", "Workplane UUID"}};
    json dist_prop = {{"type", "number"}, {"description", "Distance in mm"}};

    constraint_path(
            "coincident", "createCoincidentConstraint", "Create coincident constraint",
            "Constrains two points to be at the same location.",
            {{"entity1", ep_schema}, {"entity2", ep_schema}, {"wrkpl", wrkpl_prop}});

    constraint_path(
            "distance", "createDistanceConstraint", "Create distance constraint",
            "Sets the distance between two points.",
            {{"entity1", ep_schema}, {"entity2", ep_schema}, {"distance", dist_prop}, {"wrkpl", wrkpl_prop},
             {"measurement", {{"type", "boolean"}, {"default", false}, {"description", "If true, creates a measurement (read-only) constraint"}}}});

    constraint_path(
            "h-distance", "createHDistanceConstraint", "Create horizontal distance constraint",
            "Sets the horizontal distance of a point. If entity2 is omitted, measures from the workplane origin.",
            {{"entity1", ep_schema}, {"distance", dist_prop}, {"wrkpl", wrkpl_prop},
             {"entity2", ep_schema}});

    constraint_path(
            "v-distance", "createVDistanceConstraint", "Create vertical distance constraint",
            "Sets the vertical distance of a point. If entity2 is omitted, measures from the workplane origin.",
            {{"entity1", ep_schema}, {"distance", dist_prop}, {"wrkpl", wrkpl_prop},
             {"entity2", ep_schema}});

    constraint_path(
            "horizontal", "createHorizontalConstraint", "Create horizontal constraint",
            "Constrains two points to have the same Y coordinate (horizontal alignment). Pass a line UUID as entity1 to constrain the whole line (auto-expands to endpoints).",
            {{"entity1", ep_schema}, {"wrkpl", wrkpl_prop}, {"entity2", ep_schema}});

    constraint_path(
            "vertical", "createVerticalConstraint", "Create vertical constraint",
            "Constrains two points to have the same X coordinate (vertical alignment). Pass a line UUID as entity1 to constrain the whole line (auto-expands to endpoints).",
            {{"entity1", ep_schema}, {"wrkpl", wrkpl_prop}, {"entity2", ep_schema}});

    constraint_path(
            "parallel", "createParallelConstraint", "Create parallel constraint",
            "Constrains two lines to be parallel.",
            {{"entity1", ep_schema}, {"entity2", ep_schema}, {"wrkpl", wrkpl_prop}});

    constraint_path(
            "perpendicular", "createPerpendicularConstraint", "Create perpendicular constraint",
            "Constrains two lines to be perpendicular.",
            {{"entity1", ep_schema}, {"entity2", ep_schema}, {"wrkpl", wrkpl_prop}});

    constraint_path(
            "equal-length", "createEqualLengthConstraint", "Create equal length constraint",
            "Constrains two lines to have the same length.",
            {{"entity1", ep_schema}, {"entity2", ep_schema}, {"wrkpl", wrkpl_prop}});

    constraint_path(
            "equal-radius", "createEqualRadiusConstraint", "Create equal radius constraint",
            "Constrains two circles or arcs to have the same radius.",
            {{"entity1", ep_schema}, {"entity2", ep_schema}});

    constraint_path(
            "diameter", "createDiameterConstraint", "Create diameter constraint",
            "Sets the diameter of a circle or arc.",
            {{"entity", uuid_schema()}, {"distance", dist_prop}});

    constraint_path(
            "radius", "createRadiusConstraint", "Create radius constraint",
            "Sets the radius of a circle or arc.",
            {{"entity", uuid_schema()}, {"distance", dist_prop}});

    constraint_path(
            "midpoint", "createMidpointConstraint", "Create midpoint constraint",
            "Constrains a point to be at the midpoint of a line.",
            {{"point", ep_schema}, {"line", uuid_schema()}, {"wrkpl", wrkpl_prop}});

    constraint_path(
            "angle", "createAngleConstraint", "Create angle constraint",
            "Sets the angle between two lines.",
            {{"entity1", ep_schema}, {"entity2", ep_schema}, {"angle", {{"type", "number"}, {"description", "Angle in degrees"}}}, {"wrkpl", wrkpl_prop},
             {"negative", {{"type", "boolean"}, {"default", false}}}});

    constraint_path(
            "point-on-line", "createPointOnLineConstraint", "Create point-on-line constraint",
            "Constrains a point to lie on a line.",
            {{"point", ep_schema}, {"line", uuid_schema()}, {"wrkpl", wrkpl_prop}});

    constraint_path(
            "point-on-circle", "createPointOnCircleConstraint", "Create point-on-circle constraint",
            "Constrains a point to lie on a circle.",
            {{"point", ep_schema}, {"circle", uuid_schema()}});

    constraint_path(
            "arc-line-tangent", "createArcLineTangentConstraint", "Create arc-line tangent constraint",
            "Constrains an arc to be tangent to a line. The arc parameter specifies which endpoint of the arc touches the line.",
            {{"arc", ep_schema}, {"line", uuid_schema()}});

    constraint_path(
            "arc-arc-tangent", "createArcArcTangentConstraint", "Create arc-arc tangent constraint",
            "Constrains two arcs to be tangent to each other.",
            {{"arc1", ep_schema}, {"arc2", ep_schema}});

    constraint_path(
            "symmetric-h", "createSymmetricHConstraint", "Create horizontal symmetry constraint",
            "Constrains two points to be symmetric about a horizontal axis.",
            {{"entity1", ep_schema}, {"entity2", ep_schema}, {"wrkpl", wrkpl_prop}});

    constraint_path(
            "symmetric-v", "createSymmetricVConstraint", "Create vertical symmetry constraint",
            "Constrains two points to be symmetric about a vertical axis.",
            {{"entity1", ep_schema}, {"entity2", ep_schema}, {"wrkpl", wrkpl_prop}});

    constraint_path(
            "symmetric-line", "createSymmetricLineConstraint", "Create line symmetry constraint",
            "Constrains two points to be symmetric about a line.",
            {{"entity1", ep_schema}, {"entity2", ep_schema}, {"line", uuid_schema()}, {"wrkpl", wrkpl_prop}});

    constraint_path(
            "point-line-distance", "createPointLineDistanceConstraint", "Create point-line distance constraint",
            "Sets the distance from a point to a line.",
            {{"point", ep_schema}, {"line", uuid_schema()}, {"distance", dist_prop}, {"wrkpl", wrkpl_prop}});

    paths["/api/constraints/{uuid}"]["delete"] = {
            {"operationId", "deleteConstraint"},
            {"summary", "Delete a constraint"},
            {"description", "Deletes a single constraint by UUID."},
            {"parameters",
             {{{"name", "uuid"}, {"in", "path"}, {"required", true}, {"schema", uuid_schema()}}}},
            {"responses",
             {{"200", ok_response("Delete result", {{"type", "object"}, {"properties", {{"status", {{"type", "string"}}}}}})},
              {"404", error_response()}}},
    };

    // ==================== SOLVE & EXPORT ====================
    paths["/api/solve"]["post"] = {
            {"operationId", "solve"},
            {"summary", "Solve constraints and rebuild solid models"},
            {"description", "Runs the constraint solver on all groups and rebuilds solid models. Always call this after making changes."},
            {"responses",
             {{"200", ok_response("Solve results", {{"$ref", "#/components/schemas/SolveResult"}})}}},
    };

    paths["/api/export/step"]["post"] = {
            {"operationId", "exportSTEP"},
            {"summary", "Export as STEP file"},
            {"description", "Exports the solid model to a STEP file."},
            {"requestBody",
             json_request_body(
                     {{"type", "object"},
                      {"required", {"path"}},
                      {"properties",
                       {{"path", {{"type", "string"}, {"description", "Output file path"}}},
                        {"group", {{"allOf", {{{"$ref", "#/components/schemas/UUID"}}}}, {"description", "Group to export (default: last group)"}}}}}})},
            {"responses",
             {{"200", ok_response("Export result", {{"type", "object"}, {"properties", {{"status", {{"type", "string"}}}}}})},
              {"400", error_response()}}},
    };

    paths["/api/export/stl"]["post"] = {
            {"operationId", "exportSTL"},
            {"summary", "Export as STL file"},
            {"description", "Exports the solid model to an STL file. Set current group to the desired 3D group first."},
            {"requestBody",
             json_request_body(
                     {{"type", "object"},
                      {"required", {"path"}},
                      {"properties",
                       {{"path", {{"type", "string"}, {"description", "Output file path"}}},
                        {"group", {{"allOf", {{{"$ref", "#/components/schemas/UUID"}}}}, {"description", "Group to export (default: current group)"}}}}}})},
            {"responses",
             {{"200", ok_response("Export result", {{"type", "object"}, {"properties", {{"status", {{"type", "string"}}}}}})},
              {"400", error_response()}}},
    };

    paths["/api/undo"]["post"] = {
            {"operationId", "undo"},
            {"summary", "Undo last action"},
            {"description", "Undoes the last action."},
            {"responses",
             {{"200", ok_response("Undo result", {{"type", "object"}, {"properties", {{"status", {{"type", "string"}}}}}})}}},
    };

    paths["/api/redo"]["post"] = {
            {"operationId", "redo"},
            {"summary", "Redo last undone action"},
            {"description", "Redoes the last undone action."},
            {"responses",
             {{"200", ok_response("Redo result", {{"type", "object"}, {"properties", {{"status", {{"type", "string"}}}}}})}}},
    };

    return spec;
}

} // namespace dune3d
