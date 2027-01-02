# Kalve agent protocol, version 1

How the program `kalve137-mcp` talks to a running Kalve window. The agent never sees these messages, it sees the MCP tools that `kalve137-mcp` builds from them. Both sides are tested against this file: each JSON block marked `example` is parsed by the tests of both.

## Connection

- Kalve listens only while "Let AI agents connect (beta)" is on. The socket is a named pipe on Windows and a Unix socket elsewhere, open to the same user only. There is no network port
- The socket gets a new random name at each start. Kalve writes it to `agent.json` in its local app data folder and removes the file when it stops listening. `KALVE137_AGENT_FILE` names another file, for tests, and both sides read it
- `socket` is the full address as the system knows it, a pipe path on Windows and a file path elsewhere
- With several Kalve windows the last one started owns the file. A file whose socket doesn't answer means Kalve is gone

```json example agent-file
{"protocol": 1, "socket": "\\\\.\\pipe\\kalve137-agent-5f0c2f6c9d1e4b7a", "pid": 4242, "version": "0.2.0"}
```

- One JSON object per line in UTF-8, ended by `\n`, no line break inside. A request line holds 1 MiB at most and nests at most 32 levels deep, an answer holds 32 MiB
- `id` is a whole number from 0. `id`, `method` and `params` are always there, `params` is `{}` when a method takes nothing
- The client sends a request and Kalve answers with the same `id`. Kalve never sends anything unasked. A client may send the next request before the answer came, they are worked off in order
- Four clients at most. They share one queue. The fifth gets `too_many_clients` and is closed
- A line that isn't a JSON object or nests too deep gets an answer with `id` null and `bad_json`. A line that is too long gets `too_long`, and Kalve closes that connection

## Hello

The first request of a connection. Anything else before it gets `hello_first`. So does a connection that says nothing for 10 seconds, and Kalve closes it.

```json example request
{"id": 1, "method": "hello", "params": {"protocol": 1, "client": "kalve137-mcp 0.1.0"}}
```

```json example answer
{"id": 1, "result": {"protocol": 1, "app": "Kalve 137 0.2.0", "design": "plate", "revision": 12, "units": {"length": "mm", "angle": "deg"}}}
```

Another protocol number gets `wrong_protocol` with both numbers in the message.

## Answers

An answer has either `result` or `error`.

```json example answer
{"id": 7, "error": {"code": "unknown_ref", "message": "Body1 has no face \"top\"", "hint": "Call get_body for the faces and edges it has now", "data": {"ref": "face:4.0:top", "candidates": ["face:4.0:F4/p0/end"]}}}
```

`message` says what is wrong in a sentence a person understands. `hint`, when there, says what to do next. `data` is optional.

| Code | Meaning |
| --- | --- |
| `bad_json`, `too_long`, `hello_first`, `wrong_protocol`, `too_many_clients` | The connection rules above |
| `unknown_method` | No such method, or one this version of Kalve doesn't have yet |
| `bad_params` | A field is missing, unknown, of the wrong type or out of range. `data.field` names it |
| `unknown_ref` | A feature, body, face, edge, profile or parameter that isn't there now. For a face or an edge `data.candidates` lists up to five refs with the closest names. They are suggestions, never what was meant |
| `ambiguous_ref` | A name that fits several faces or edges. `data.candidates` lists up to 20 refs that fit one |
| `bad_expression` | A value or parameter Kalve can't work out |
| `busy` | The user is in a tool, a sketch or a dialog, or a design is opening. Writes only, reads still work. Try again later or ask the user |
| `changed` | The design isn't at `expected_revision` any more. Read it again |
| `not_yours` | `undo_last` when the user made the newest step |
| `would_break` | The write broke the rebuild and was taken back. `data` is a change report, see Writes |
| `not_as_expected` | The write rebuilt but missed what `expect` said, and was taken back. `data` is a change report with `expected`, see Writes |
| `failed` | Kalve couldn't do it. The message says why, the design is as before |

Unknown fields are refused, never ignored, so a misspelled option can't pass unseen.

## Values

- Lengths are millimeters, angles degrees, areas square millimeters and volumes cubic millimeters
- A **value** is a number or an expression in a string, such as `"wall * 2"`, `"12 mm"` or `"length / 2 - 3 mm"`. An expression stays linked to its parameters, a number doesn't. Prefer expressions for anything that should follow a parameter
- Numbers in an answer are rounded to 0.000001. A number Kalve can't work out is null
- `unit` is `mm`, `deg`, `mm2` or `mm3`, and null for a plain number
- Numbers must be finite. Points are `[x, y]` in a sketch and `[x, y, z]` in space

## Refs

A ref is a string that names one thing. Clients take refs from answers and pass them on unchanged.

| Ref | Names |
| --- | --- |
| `feature:4` | A feature in the timeline |
| `body:4.0` | The body feature 4 made, part 0 |
| `face:4.0:F4/p0/end` | A face of that body by its stored name |
| `edge:4.0:F4/p0/end\|F4/p0/side/c7` | An edge by the names of the faces beside it |
| `profile:3:0` | A closed region of sketch feature 3 |
| `plane:xy`, `plane:xz`, `plane:yz`, `axis:x`, `axis:y`, `axis:z` | The origin |
| `param:wall` | A parameter |

- A name starts with the feature and the pick that made the face, `F4/p0/end` is the end face of the first profile of feature 4. A face on a pattern copy or cut into another body carries a mark at the end, `F2/p1/end@F8.2`. Names may hold `@`, `|` and brackets, so a client never takes a ref apart
- A face where several faces grew together holds all their names, sorted and joined by `&`: `F4/p0/end&F7/p0/end`. An edge joins the faces beside it by `|`, sorted too. An edge that has the same face on both sides, such as the seam of a round face, names it twice
- When one name fits several faces or edges, like both rims of a cross hole, the ref ends in `#1`, `#2` and so on. That order holds for the revision it came with and no longer. Without the number such a ref gets `ambiguous_ref`. A write stores where the picked one lies, so the feature stays on it
- Face and edge names come from the features that made them, so most refs outlive a changed value. A ref that no longer fits exactly one thing is an error, never a guess
- Faces, edges and selected things in an answer also have a `hint` in words, for example "top face of Extrude1, flat, 60 x 40 mm, facing +Z". A flat face is called top, bottom, left, right, front or back only when it lies on that side of the whole body. The floor of a pocket is just a flat face facing +Z

## Revisions

- `revision` is a number that grows with every change of the open design, by the user or an agent, and also when another design is opened. It never goes back while Kalve runs and starts at a random number, so an old one never fits another design
- Every write must carry `expected_revision`, the newest one the agent has seen. If the design moved on, the write is refused with `changed`. Each change report gives the next one
- Hiding and showing things, the camera and the selection don't change it

## Reads

### `get_design`

Bodies carry the box they fill. Kalve can't be used while it measures, so on a very large design it stops after a second. A body it didn't reach has null for `min`, `max`, `size`, `volume` and `area`. It remembers the others, so asking again goes on from there. `measure` gives one body at once. `state` is `ok`, `warning`, `failed`, `suppressed` or `rolled_back`. `writable` is false with a `busy_reason` while the user is in the middle of something. `saved` is true when the file holds the design as it is, so never for one that has no file yet. `used_by` names each value that uses the parameter.

```json example request
{"id": 2, "method": "get_design", "params": {}}
```

```json example answer
{"id": 2, "result": {
  "design": "plate", "revision": 12, "saved": false, "writable": true,
  "parameters": [{"ref": "param:wall", "name": "wall", "expression": "2 mm", "value": 2.0, "unit": "mm", "used_by": ["Extrude1 distance"]}],
  "features": [
    {"ref": "feature:3", "name": "Sketch1", "type": "sketch", "state": "ok"},
    {"ref": "feature:4", "name": "Extrude1", "type": "extrude", "state": "ok"},
    {"ref": "feature:5", "name": "Fillet1", "type": "fillet", "state": "failed", "message": "The radius is too large for the picked edges"}],
  "bodies": [{"ref": "body:4.0", "name": "Body1", "visible": true, "solid": true, "min": [0.0, 0.0, 0.0], "max": [60.0, 40.0, 3.0], "size": [60.0, 40.0, 3.0], "volume": 7200.0, "area": 5400.0, "color": null}]
}}
```

`solid` false means a surface body without a volume, `volume` is null then. `color` is null or a text such as `"#f2b705"`.

### `get_feature`

The values of one feature that count now, each with the `key` that `edit_feature` takes. A hole that goes through has no `depth` and an extrude to one side no `second_distance`. `value` is negative for an extrude against the sketch normal. `expression` is null for a value typed as a number. `options` holds the choices of the feature, by its type.

```json example request
{"id": 3, "method": "get_feature", "params": {"feature": "feature:4"}}
```

```json example answer
{"id": 3, "result": {
  "ref": "feature:4", "name": "Extrude1", "type": "extrude", "state": "ok", "suppressed": false,
  "values": [{"key": "distance", "value": 3.0, "unit": "mm", "expression": "thickness"}, {"key": "taper", "value": 0.0, "unit": "deg", "expression": null}],
  "options": {"operation": "new_body", "extent": "one_side", "end": "distance"},
  "uses": ["feature:3"], "bodies": ["body:4.0"]
}}
```

A sketch also answers with `plane`, `origin`, `x_axis`, `y_axis`, `normal`, `solve` and `profiles` in the form `add_sketch` uses. `plane` is null for a sketch on a face, the axes say where it lies. `solve` can also be `failed`. A sketch that wasn't built has no `solve` and no `profiles`. Its `entities`, `constraints`, the `outline` of its profiles and its dimensions in `values`, with keys such as `d1`, come with the version that has `add_sketch`.

### `get_body`

The faces and edges of one body. This is where refs for sketches, holes, fillets and measuring come from. `kinds` limits the answer to `"faces"` or `"edges"`, `from_feature` to the faces one feature made and the edges beside them. At most 500 of each come back, `more` says how many are left and `offset` starts further on.

```json example request
{"id": 4, "method": "get_body", "params": {"body": "body:4.0", "kinds": ["faces", "edges"]}}
```

```json example answer
{"id": 4, "result": {
  "ref": "body:4.0", "name": "Body1", "revision": 12,
  "faces": [{"ref": "face:4.0:F4/p0/end", "hint": "top face of Extrude1, flat, 60 x 40 mm, facing +Z", "kind": "plane", "area": 2400.0, "center": [30.0, 20.0, 3.0], "normal": [0.0, 0.0, 1.0], "sketch": {"origin": [0.0, 0.0, 3.0], "x_axis": [1.0, 0.0, 0.0], "y_axis": [0.0, 1.0, 0.0], "normal": [0.0, 0.0, 1.0]}}],
  "edges": [{"ref": "edge:4.0:F4/p0/end|F4/p0/side/c7", "hint": "edge between top and front face of Extrude1, line, 60 mm, along X", "kind": "line", "length": 60.0, "from": [0.0, 0.0, 3.0], "to": [60.0, 0.0, 3.0], "convex": true}],
  "more": {"faces": 0, "edges": 0}
}}
```

A flat face has `sketch`, the origin and axes a sketch on it would have, so an agent can work out `[x, y]` before it draws. `offset` skips that many faces and that many edges.

`kind` is `plane`, `cylinder`, `cone`, `sphere`, `torus` or `other` for faces and `line`, `circle` or `other` for edges.

- Only a flat face has `normal` and `sketch`
- A cylinder, a sphere, a torus and a circle have `radius`. Their `center` lies on the axis, also when only part of the round is there. The `radius` of a torus is that of the ring, `tube_radius` that of the tube, which is the radius of a fillet around a rim
- A cylinder, a cone, a torus and a circle have `axis`, a direction
- A cylinder and a cone have `hollow`, true when the material lies outside of it, as in a hole
- `center` of all other faces is the middle of their area
- `convex` is true for an outer corner and false for an inner one, and null where the faces meet smoothly or it can't be told

### `get_selection`

What the user has selected in the window, in the order they picked it. This is how "this face" gets a ref. Empty when nothing is selected. `ref` is null for what has no ref: a corner of a body, a line or point of a sketch and a part of an unfinished preview. The `hint` says what it is.

```json example request
{"id": 25, "method": "get_selection", "params": {}}
```

```json example answer
{"id": 25, "result": {"revision": 12, "selected": [{"ref": "face:4.0:F4/p0/end", "hint": "top face of Extrude1, flat, 60 x 40 mm, facing +Z"}]}}
```

### `measure`

The rows the Measure tool of Kalve shows, each a named number. `main` names the one that matters most, and it comes first. One ref of a face, an edge or a body gives its own facts. Two refs of faces or edges give what lies between them.

```json example request
{"id": 5, "method": "measure", "params": {"a": "face:4.0:F4/p0/side/c11", "b": "face:4.0:F4/p0/side/c13"}}
```

```json example answer
{"id": 5, "result": {"main": "centers", "rows": [
  {"name": "centers", "value": 50.0, "unit": "mm", "from": [5.0, 5.0, 1.5], "to": [55.0, 5.0, 1.5]},
  {"name": "gap", "value": 46.8, "unit": "mm", "from": [6.6, 5.0, 1.5], "to": [53.4, 5.0, 1.5]},
  {"name": "closest", "value": 46.8, "unit": "mm", "from": [6.6, 5.0, 0.0], "to": [53.4, 5.0, 0.0]},
  {"name": "delta_x", "value": 50.0, "unit": "mm", "from": [5.0, 5.0, 1.5], "to": [55.0, 5.0, 1.5]},
  {"name": "delta_y", "value": 0.0, "unit": "mm", "from": [55.0, 5.0, 1.5], "to": [55.0, 5.0, 1.5]},
  {"name": "delta_z", "value": 0.0, "unit": "mm", "from": [55.0, 5.0, 1.5], "to": [55.0, 5.0, 1.5]},
  {"name": "first_diameter", "value": 3.2, "unit": "mm", "from": [6.6, 5.0, 1.5], "to": [3.4, 5.0, 1.5]},
  {"name": "second_diameter", "value": 3.2, "unit": "mm", "from": [56.6, 5.0, 1.5], "to": [53.4, 5.0, 1.5]}
], "failed": []}}
```

Two holes are two different numbers: `centers` is the spacing of their axes, `gap` the space between their rims.

| `name` | What it is |
| --- | --- |
| `distance` | Between two parallel faces or lines, or from a line to a parallel face, square to them |
| `centers` | Between the parallel axes of two holes, cylinders or circles, 0 when they share one |
| `to_center` | From a line or face to the axis of a round one |
| `play` | The radius of a hole minus that of the pin in it and minus `centers`. Negative when they overlap. The main row whenever it is there |
| `wall` | The material between a hole and the outside of the same body around it, at its thinnest. Negative when the hole breaks through |
| `step` | The difference of two radii on one axis |
| `height` | From a circle to a face parallel to it |
| `gap` | Between two rims beside each other, or from a rim to the line or face. Negative when they overlap |
| `closest` | Between the two nearest points |
| `angle`, `other_angle` | The opening between the two as they lie, 0 to 180, and what is left to 180. With a hole, cylinder or circle the smaller one, 0 to 90 |
| `delta_x`, `delta_y`, `delta_z` | The way from `a` to `b` along the axes, negative when `b` lies on the lower side. Only for two parallel lines and where `centers` is the main row |
| `first_diameter`, `second_diameter`, `first_radius`, `second_radius` | The sizes of `a` and `b`. The radius for less than half a turn |
| `diameter`, `radius`, `depth`, `length`, `area` | The facts of one face or edge |
| `volume`, `area`, `size_x`, `size_y`, `size_z` | The facts of one body. A surface body has no `volume` |
| `center_x`, `center_y`, `center_z` | The center of one round thing, or the center of mass of one body |

- A row has `from` and `to` when it lies between two points
- Only rows that make sense for the pair are there. `failed` names those Kalve couldn't work out, so a missing number is never silent

### `check_design`

`ok` is true only when nothing is wrong. `overlaps` compares visible solid bodies, touching isn't an overlap. A check that couldn't finish is listed in `unchecked` as `{"refs": ["body:4.0", "body:9.0"], "message": "..."}` and makes `ok` false. Kalve can't be used while it checks, so it stops after a second, small bodies are compared first and a pair gets a quarter of a second. Some pairs of complex bodies can't be stopped midway and hold it for longer. It remembers what it checked, so asking again goes on from there, until only pairs that take too long are left. `unchecked` lists 50 entries at most, a last one without `refs` says how many more there are and how many of all wait for another call.

```json example request
{"id": 6, "method": "check_design", "params": {}}
```

```json example answer
{"id": 6, "result": {
  "ok": false,
  "failed": [{"ref": "feature:5", "name": "Fillet1", "message": "The radius is too large for the picked edges"}],
  "warnings": [],
  "invalid_bodies": [{"ref": "body:4.0", "name": "Body1", "message": "The body isn't a valid closed solid"}],
  "overlaps": [{"a": "body:4.0", "b": "body:9.0", "volume": 12.5, "min": [1.0, 1.0, 0.0], "max": [2.0, 2.0, 3.0]}],
  "unchecked": []
}}
```

### `render_view`

A picture that leaves the user's camera alone. `direction` is `front`, `back`, `left`, `right`, `top`, `bottom` or `iso`. `bodies` limits what is drawn. The picture always holds all of it. Width and height are 64 to 2048 and 1024 x 768 when left out. `direction` is required, all visible bodies are drawn when `bodies` is left out.

```json example request
{"id": 8, "method": "render_view", "params": {"direction": "iso", "bodies": ["body:4.0"], "width": 1024, "height": 768}}
```

```json example answer
{"id": 8, "result": {"mime": "image/png", "width": 1024, "height": 768, "data": "iVBORw0KGgo=", "direction": "iso", "bodies": ["body:4.0"]}}
```

## Writes

Every write is one undo step labeled "Agent: ..." and answers with a **change report** of what really happened, read from the rebuilt design.

Fields every write takes:

- `expected_revision`, required, see Revisions
- `keep_if_broken`, optional, false by default: keep a write that makes a feature fail. Otherwise it is taken back and the answer is the error `would_break`, with the change report in `data` and the design as before
- `name`, optional, for writes that make a feature
- `expect`, optional: what the agent says the design will be after this write. Kalve measures it on the rebuilt design. When one point is missed, the write is taken back with `not_as_expected`, unless `keep_if_broken` is true

`expect` holds at least one of these:

- `body_count`: all bodies of the design, hidden ones included
- `volume_change`: after minus before, of all bodies together, or of `body` when it is given
- `size` along X, Y and Z, and `volume`: of `body`, or of the one body the write added or changed. When it added or changed several and none is named, the point counts as missed and the message says how many there were
- `tolerance_mm` for `size`, 0.01 when left out, and `tolerance_share` for volumes, 0.001 when left out. A `volume_change` of 0 allows 0.001 cubic mm

```json example request
{"id": 26, "method": "extrude", "params": {"sketch": "feature:9", "profiles": "all", "operation": "new_body", "distance": 3.0, "expect": {"body_count": 1, "size": [60.0, 40.0, 3.0], "volume": 7200.0, "volume_change": 7200.0, "tolerance_mm": 0.01, "tolerance_share": 0.001}, "expected_revision": 12}}
```

```json example answer
{"id": 9, "result": {
  "revision": 13, "kept": true,
  "made": {"ref": "feature:6", "name": "Extrude2", "type": "extrude", "state": "ok"},
  "newly_failed": [], "newly_warned": [], "repaired": [], "still_failed": [], "moved_picks": [],
  "bodies_added": [], "bodies_removed": [],
  "bodies_changed": [{"ref": "body:4.0", "name": "Body1", "size_before": [60.0, 40.0, 3.0], "size_after": [60.0, 40.0, 3.0], "volume_before": 7200.0, "volume_after": 7180.0}],
  "expected": [{"what": "volume_change", "expected": -20.0, "measured": -20.0, "met": true}],
  "notes": []
}}
```

- A write breaks the design when a feature fails now that didn't before, the new one included. Features that failed before stand in `still_failed`
- `moved_picks` lists features that still rebuild but found a picked face or edge only by its old place, since no name fits anymore, as `{"ref": "feature:8", "name": "Fillet2", "message": "..."}`. The write is kept, the agent has to look
- `expected` has one entry per point of `expect` and is empty without one
- `notes` holds what an agent would otherwise miss, in sentences. Always a note: a write that changed no body, a cut that removed nothing, a body that split in several pieces, a body that is gone and a sketch that isn't fully fixed
- `made` is null when nothing new was made, as in `set_parameter`

```json example answer
{"id": 10, "error": {"code": "would_break", "message": "Fillet1 failed: the radius is too large for the picked edges. Nothing was changed", "hint": "Try a radius below 1.5 mm", "data": {
  "revision": 13, "kept": false, "made": null,
  "newly_failed": [{"ref": "feature:7", "name": "Fillet1", "message": "The radius is too large for the picked edges"}],
  "newly_warned": [], "repaired": [], "still_failed": [], "moved_picks": [],
  "bodies_added": [], "bodies_removed": [], "bodies_changed": [], "expected": [], "notes": []}}}
```

### `add_parameter` and `set_parameter`

`add_parameter` refuses a name that is taken, `set_parameter` one that isn't there.

```json example request
{"id": 11, "method": "add_parameter", "params": {"name": "wall", "expression": "2 mm", "expected_revision": 12}}
```

```json example request
{"id": 12, "method": "set_parameter", "params": {"name": "wall", "expression": "3 mm", "expected_revision": 13}}
```

### `add_sketch`

`plane` is an origin plane, a flat face or a plane feature. The answer to `add_sketch` gives the sketch axes in space, so an agent knows where `[x, y]` ends up, and the normal, the way a positive extrude goes. Beware: the normal of `plane:xz` is -Y, of `plane:xy` +Z and of `plane:yz` +X.

```json example request
{"id": 13, "method": "add_sketch", "params": {
  "plane": "plane:xy", "name": "Outline", "expected_revision": 13,
  "entities": [
    {"id": "outer", "type": "rectangle", "corner": [0.0, 0.0], "opposite": [60.0, 40.0]},
    {"id": "hole", "type": "circle", "center": [5.0, 5.0], "radius": 1.6},
    {"id": "middle", "type": "line", "from": [30.0, 0.0], "to": [30.0, 40.0], "construction": true},
    {"id": "bow", "type": "arc", "center": [30.0, 40.0], "from": [35.0, 40.0], "to": [25.0, 40.0]},
    {"id": "mark", "type": "point", "at": [10.0, 10.0]}],
  "constraints": [
    {"type": "coincident", "of": ["outer.bottom_left", "origin"]},
    {"type": "distance", "of": ["outer.bottom"], "value": "length"},
    {"type": "horizontal_distance", "of": ["outer.bottom_left", "hole.center"], "value": 5.0},
    {"type": "diameter", "of": ["hole"], "value": "3.2 mm"}]
}}
```

- Arcs run counterclockwise from `from` to `to`
- A rectangle becomes four lines `outer.bottom`, `outer.right`, `outer.top` and `outer.left` that are kept horizontal and vertical, with corners `outer.bottom_left`, `outer.bottom_right`, `outer.top_right` and `outer.top_left`. Lines and arcs have `.from` and `.to`, circles and arcs `.center`, a point is named by its own id
- Ends that are given at the same place share one point, so an outline closes by itself
- `type` of a constraint is one of `coincident`, `horizontal`, `vertical`, `parallel`, `perpendicular`, `tangent`, `equal`, `point_on_curve`, `midpoint`, `symmetric`, and with a `value` `distance`, `horizontal_distance`, `vertical_distance`, `radius`, `diameter` and `angle`
- What `of` holds, in this order:

| `type` | `of` |
| --- | --- |
| `coincident` | two points |
| `horizontal`, `vertical` | one line, or two points that end up level or above each other |
| `parallel`, `perpendicular` | two lines |
| `tangent` | two curves, at least one round |
| `equal` | two lines, or two round curves |
| `point_on_curve`, `midpoint` | a point, then the curve. For `midpoint` the curve is a line |
| `symmetric` | two points, then the line between them |
| `distance` | one line, or two points, or a point then a line |
| `horizontal_distance`, `vertical_distance` | two points, always positive, the side stays as drawn |
| `radius`, `diameter` | one circle or arc |
| `angle` | two lines, above 0 and below 180: the corner between them as a drawing shows it, seen from where they meet. The order the ends were drawn in doesn't matter |

- The only fixed thing is `origin`. To put a point on a sketch axis use `horizontal` or `vertical` with the point and `origin`
- Coordinates and the `radius` of a drawn circle are plain numbers and only a start: the constraints decide. Expressions go into constraints with a `value`. `construction` is for lines, arcs, circles and rectangles
- A sketch whose constraints contradict each other isn't added. The error `failed` names them in `data.conflicting` by their place in the list, counted from 0

The change report has this in addition:

```json example sketch-report
{"sketch": {
  "ref": "feature:3", "solve": "free", "free_moves": 2, "free_entities": ["bow"], "redundant": [],
  "origin": [0.0, 0.0, 0.0], "x_axis": [1.0, 0.0, 0.0], "y_axis": [0.0, 1.0, 0.0], "normal": [0.0, 0.0, 1.0],
  "profiles": [{"ref": "profile:3:0", "area": 2391.96, "center": [30.1, 20.1], "outline": ["outer.bottom", "outer.right", "outer.top", "outer.left"], "holes": 1}, {"ref": "profile:3:1", "area": 8.04, "center": [5.0, 5.0], "outline": ["hole"], "holes": 0}],
  "dimensions": [{"key": "d1", "type": "distance", "of": ["outer.bottom"], "value": 60.0, "expression": "length"}]
}}
```

`profiles` lists every closed region, the ones inside a hole too, whether `"all"` would take them or not.

`solve` is `fixed` when nothing can move and `free` when something can.

### `extrude`

`profiles` is a list of profile refs or `"all"` with a `sketch`. `operation` is `new_body`, `join`, `cut` or `intersect` and must be given. `end` is `distance`, `all` or a face or plane ref to stop at. A positive distance goes along the sketch normal, which points out of the material for a sketch on a face. So a cut into the part needs a negative distance and a boss a positive one.

```json example request
{"id": 14, "method": "extrude", "params": {"sketch": "feature:3", "profiles": "all", "operation": "new_body", "distance": "thickness", "expected_revision": 13}}
```

```json example request
{"id": 15, "method": "extrude", "params": {"profiles": ["profile:5:0"], "operation": "cut", "distance": -2.0, "extent": "one_side", "end": "distance", "taper": 0.0, "expected_revision": 13}}
```

- `extent` is `one_side` when left out, or `symmetric` or `two_sides`. For `symmetric` the distance is the whole length, half on each side. `two_sides` needs `second_distance`, which goes the other way
- `end` is `distance` when left out. With `all` the extrude runs through everything on the side the sign of `distance` says, 1 or -1 is enough, and with the other extents through both sides
- `taper` is 0 when left out, a positive one gets narrower along the way
- With a face or plane as `end`, `distance`, `extent` and `second_distance` are left out and refused when given, and the extrude goes to it on whichever side it lies
- `"all"` is the drawing read as material: a closed shape inside an outline stays a hole, and a shape inside that hole is material again. So a plate drawn with four circles gets four holes. To fill a hole, name its profile ref too
- `cut` and `intersect` act on every solid body the extrude overlaps, `join` on every one it touches. `bodies_changed` lists them

### `hole`

Holes at points of a sketch, or at `[x, y, z]` places on a flat face. `points` takes a drawn point, a center, a corner or an end, by the names from `add_sketch`. `kind` is `simple` when left out. `depth` or `through` true.

- `depth` runs from the surface to the end of the straight part, a head included. Below it comes the tip of a 118 degree drill, which removes another 0.0786 x diameter cubed. Count it in `volume_change`
- A hole on a face goes into the material. A hole in a sketch goes against the sketch normal, so it fits a sketch drawn on a face. For a sketch on an origin plane under the body set `flip` to true. A hole that misses every body fails
- It cuts every solid body it overlaps

```json example request
{"id": 16, "method": "hole", "params": {"sketch": "feature:5", "points": ["mark"], "diameter": 3.2, "through": true, "kind": "simple", "expected_revision": 13}}
```

```json example request
{"id": 17, "method": "hole", "params": {"face": "face:4.0:F4/p0/end", "at": [[5.0, 5.0, 3.0]], "diameter": "screw", "depth": 6.0, "kind": "counterbore", "head_diameter": 6.0, "head_depth": 3.0, "expected_revision": 13}}
```

A `countersink` takes `head_diameter` and `head_angle`, the full angle, 90 when left out.

### `fillet` and `chamfer`

`edges` lists edge refs. A face ref stands for all edges around that face.

```json example request
{"id": 18, "method": "fillet", "params": {"edges": ["edge:4.0:F4/p0/side/c7|F4/p0/side/c8"], "radius": 3.0, "expected_revision": 13}}
```

```json example request
{"id": 19, "method": "chamfer", "params": {"edges": ["face:4.0:F4/p0/end"], "distance": 0.5, "expected_revision": 13}}
```

### `pattern`

Repeats a body. `count` includes the first one, is 2 to 100 and may be an expression. The copies belong to the same body: `body_count` stays, the volume grows. For `circular`, `angle` is the whole turn and is shared out over the copies, 360 when left out. For less than a full turn the last copy sits at `angle`. `axis` is an origin axis, a straight edge or an axis feature.

```json example request
{"id": 20, "method": "pattern", "params": {"body": "body:4.0", "kind": "linear", "axis": "axis:x", "count": 3, "spacing": 70.0, "expected_revision": 13}}
```

```json example request
{"id": 21, "method": "pattern", "params": {"body": "body:4.0", "kind": "circular", "axis": "axis:z", "count": 6, "angle": 360.0, "expected_revision": 13}}
```

### `edit_feature`

Sets values by the keys that `get_feature` lists, or turns a feature off and on.

```json example request
{"id": 22, "method": "edit_feature", "params": {"feature": "feature:4", "values": {"distance": "thickness * 2"}, "expected_revision": 13}}
```

```json example request
{"id": 23, "method": "edit_feature", "params": {"feature": "feature:5", "suppressed": true, "expected_revision": 13}}
```

### `undo_last`

Takes back the newest step if an agent made it, also after a reconnect. A step of the user on top gets `not_yours`. It takes `expected_revision` and nothing else. The answer is a change report.

```json example request
{"id": 24, "method": "undo_last", "params": {"expected_revision": 13}}
```

## What is left out on purpose

No method opens, saves, exports or deletes a file, runs a command or changes a setting. The user saves.
