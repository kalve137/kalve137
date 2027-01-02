# Kalve agent protocol, version 1

How the program `kalve137-mcp` talks to a running Kalve window. The agent never sees these messages, it sees the MCP tools that `kalve137-mcp` builds from them. Both sides are tested against this file: each JSON block marked `example` is parsed by the tests of both.

## Connection

- Kalve listens only while "Let AI agents connect (beta)" is on. The socket is a named pipe on Windows and a Unix socket elsewhere, open to the same user only. There is no network port
- The socket gets a new random name at each start. `socket` is its full address as the system knows it, a pipe path on Windows and a file path elsewhere
- Each running Kalve writes its own file `agents/<pid>.json` in its local app data folder and removes it when it stops listening. A crash leaves the file behind, so at start Kalve removes those whose process is gone
- `KALVE137_AGENT_FILE` names one file to use instead of the folder. It wins on both sides and is meant for tests

```json example agent-file
{"protocol": 1, "socket": "\\\\.\\pipe\\kalve137-agent-5f0c2f6c9d1e4b7a", "pid": 4242, "version": "0.2.0"}
```

How a client finds the window that listens, each time it connects:

1. List the `.json` files in `agents`, the one written last first. With `KALVE137_AGENT_FILE` set, that file is the whole list
2. Skip a file whose process `pid` isn't running or belongs to another user, and a file whose socket doesn't answer
3. Connect to the first one left. Before the first request ask the system which process serves the socket, on Windows with `GetNamedPipeServerProcessId`, on Linux and macOS with the credentials of the peer. It has to be `pid` and run as the client's own user. If it isn't, send nothing, close and tell the user, since another program may have taken the name
4. When no file is left, Kalve isn't running or the setting is off

A client stays with its window until the connection ends.

- One JSON object per line in UTF-8, ended by `\n`, no line break inside. A request line holds 1 MiB at most, nests at most 32 levels deep and has no object with more than 256 keys, a repeated key counted each time. An answer holds 32 MiB
- `id` is a whole number from 0. `id`, `method` and `params` are always there, `params` is `{}` when a method takes nothing
- The client sends a request and Kalve answers with the same `id`. Kalve sends nothing unasked but the last line before it closes a connection. A client may send the next request before the answer came, they are worked off in order
- A line that isn't a JSON object, nests too deep or holds an object with too many keys gets an answer with `id` null and `bad_json`. The connection stays open. A line that is too long gets `too_long`, and Kalve closes that connection
- A request without an `id`, or with one that isn't a whole number from 0, gets `bad_params` with `id` null and `data.field` `id`. The connection stays open

Four clients at most, they share one queue. When a fifth one comes, Kalve closes the client that was quiet longest and first sends it this line, so it can read why:

```json example answer
{"id": null, "error": {"code": "closed", "message": "Kalve closed this connection to make room for another program", "hint": "Connect again", "revision": 12}}
```

A client with a request that waits or is being worked on isn't quiet and is never closed for this. One that doesn't read its answers is quiet. When all four are at work, the fifth gets `too_many_clients` and is closed. A request that crosses with `closed` on its way was never read, so nothing was changed.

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
{"id": 7, "error": {"code": "unknown_ref", "message": "Body1 has no face \"top\"", "hint": "Call get_body for the faces and edges it has now", "revision": 12, "data": {"ref": "face:4.0:top", "candidates": ["face:4.0:F4/p0/end"]}}}
```

`message` says what is wrong in a sentence a person understands. `hint`, when there, says what to do next. `data` is optional. `revision` is in every `result` and in every `error`, those of the connection rules included. It is the revision of the design when the answer was made, see Revisions.

| Code | Meaning |
| --- | --- |
| `bad_json`, `too_long`, `hello_first`, `wrong_protocol`, `too_many_clients`, `closed` | The connection rules above |
| `unknown_method` | No such method, or one this version of Kalve doesn't have yet |
| `bad_params` | A field is missing, unknown, of the wrong type or out of range. `data.field` names it. Also a ref that holds for one revision only without `expected_revision` |
| `unknown_ref` | A feature, body, face, edge, profile or parameter that isn't there now. For a face or an edge `data.candidates` lists up to five refs with the closest names. They are suggestions, never what was meant |
| `ambiguous_ref` | A name that fits several faces or edges. `data.candidates` lists up to 20 refs that fit one |
| `bad_expression` | A value or parameter Kalve can't work out |
| `busy` | The user is in a tool, a sketch or a dialog, or a design is opening. Writes only, reads still work. Try again later or ask the user |
| `changed` | The design isn't at `expected_revision` any more. Reads and writes. Read it again, never send the same request with only the number changed |
| `not_yours` | `undo_last` when the user made the newest step |
| `would_break` | The write broke the rebuild and was taken back. `data` is a change report, see Writes |
| `not_as_expected` | The write rebuilt but missed what `expect` said, and was taken back. `data` is a change report with `expected`, see Writes |
| `failed` | Kalve couldn't do it. The message says why, the design is as before. Always has a `hint` |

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
- When one name fits several faces or edges, like both rims of a cross hole, the ref ends in `#1`, `#2` and so on. Without the number such a ref gets `ambiguous_ref`. A write stores where the picked one lies, so the feature stays on it
- Faces, edges and selected things in an answer also have a `hint` in words, for example "top face of Extrude1, flat, 60 x 40 mm, facing +Z". A flat face is called top, bottom, left, right, front or back only when it lies on that side of the whole body. The floor of a pocket is just a flat face facing +Z

### Which refs outlive a change

| Ref | After the design changed |
| --- | --- |
| `feature:`, `body:`, `param:` and the origin | Still names the same thing as long as it is there. A parameter that was renamed is gone |
| `face:` and `edge:` without a number at the end | Follows the features that made it, so it outlives most changed values. A name that fits nothing any more gets `unknown_ref`, one that fits several gets `ambiguous_ref`. A name that still fits can lie elsewhere than before, for example when a feature was turned round, so compare the `hint` after a change |
| `face:` and `edge:` that end in `#1`, `#2` and so on | Holds for the revision it came with and no longer. The same number can name another twin |
| `profile:` | Holds for the revision it came with and no longer. A line drawn through the sketch numbers the regions anew |

A request with a ref of the last two kinds needs `expected_revision`, reads too. Without it Kalve refuses, since it can't tell whether the ref is still the right one:

```json example answer
{"id": 28, "error": {"code": "bad_params", "message": "\"edge:4.0:F4/p0/side/c7|F7/p0/side/c1#2\" holds for one revision only, so \"expected_revision\" is needed", "hint": "Pass the revision of the answer that gave this ref. If you don't have it, call get_body again for an edge or a face and get_feature for a profile", "revision": 13, "data": {"field": "expected_revision"}}}
```

## Revisions

- `revision` is a number that grows with every change of the open design, by the user or an agent, and also when another design is opened or this one is saved under a new name. It never goes back while Kalve runs and starts at a random number, so an old one never fits another design
- Every answer carries the revision it was made at. A write that is refused or taken back doesn't move it
- Every write must carry `expected_revision`, the newest one the agent has seen. Every read takes it too, there it is optional. If the design moved on, the request is refused with `changed` before anything is looked at or done, and the `revision` beside it is the new one
- An answer that comes in several parts belongs together only when all parts carry the same revision. So pass the revision of the first part with the calls for the rest
- Hiding and showing things, the camera, the selection and saving under the same name don't change it

```json example answer
{"id": 27, "error": {"code": "changed", "message": "The design was changed, it is at revision 13 and not at 12", "hint": "Read the design again before you go on", "revision": 13}}
```

## Time

- Kalve can't be used while it works on a request. So `get_design` and `check_design` stop after about a second and say in `waiting` how many bodies or pairs of bodies they didn't reach. 0 means nothing is left. Kalve remembers what it has, so the same call goes on from there, and each call gets at least one further. A client that asks again stops when `waiting` is 0 or doesn't fall any more
- After each request Kalve waits at least as long as the request took before it takes the next one of any client, so the user gets half of the time. `hello` doesn't wait. A client needs no pause of its own, the answer only comes later
- A `measure` or `get_body` that takes longer than 10 seconds is stopped and gets `failed`. A body whose facts take longer than that has null in `get_design` and doesn't count in `waiting`
- Some steps can't be stopped midway and hold Kalve until they are done. The worst time of one call, measured on a design of 1,081 bodies with up to 2,979 faces each:

| Method | What can't be stopped | Worst call |
| --- | --- | --- |
| `check_design` | Comparing one pair of bodies stops after a quarter of a second as a rule, but some steps of it can't be stopped. The validity of one body can't be stopped at all, that took 0.8 seconds at most | 17 seconds |
| `get_design` | The facts of one face | 1.5 seconds |
| `get_body` | Naming the faces and edges of the body, and each single one | 4.4 seconds |
| `measure` | The facts of one face or edge, and single steps between two | 1.4 seconds |
| `get_selection` | All of it, for 100 picks | 0.3 seconds |

- So a client waits minutes for an answer, not seconds. When the connection ends before the answer came, a read can be asked again. A write may have happened or not: read the design again, never send the write again

## Reads

Every read takes an optional `expected_revision`, and its result has `revision`. While the user is in the middle of something, the result of every read also has `busy_reason`, a sentence such as "The user is in a tool, reads give the design without it". Then the numbers are those of the design without the open tool or dialog, not what the user sees in the preview. What is drawn in an open sketch is in them already. For a sentence without "reads give", such as "The user is measuring", the reads are the same as ever and only writes have to wait.

### `get_design`

Bodies carry the box they fill. A body that wasn't reached in time has null for `min`, `max`, `size`, `volume` and `area` and counts in `waiting`, see Time. `measure` gives one body at once. `state` is `ok`, `warning`, `failed`, `suppressed` or `rolled_back`. `writable` is false when there is a `busy_reason`. `saved` is true when the file holds the design as it is, so never for one that has no file yet. `used_by` names each value that uses the parameter. A parameter Kalve can't work out has null as `value` and a `message` that says why, the others keep their values.

```json example request
{"id": 2, "method": "get_design", "params": {}}
```

```json example answer
{"id": 2, "result": {
  "design": "plate", "revision": 12, "saved": false, "writable": true, "waiting": 0,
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
  "revision": 12, "ref": "feature:4", "name": "Extrude1", "type": "extrude", "state": "ok", "suppressed": false,
  "values": [{"key": "distance", "value": 3.0, "unit": "mm", "expression": "thickness"}, {"key": "taper", "value": 0.0, "unit": "deg", "expression": null}],
  "options": {"operation": "new_body", "extent": "one_side", "end": "distance"},
  "uses": ["feature:3"], "bodies": ["body:4.0"]
}}
```

| `type` | `options` |
|---|---|
| `extrude` | `operation`, `extent`, `end` |
| `revolve` | `operation`, `axis` |
| `hole` | `kind`, `through`, `flip` |
| `shell` | `inside` |
| `pattern` | `kind`, `axis`, `body` |
| `move` | `copy`, `translation`, `axis`, `angle`, `pivot` |
| `combine` | `operation` is `join`, `cut` or `intersect`. `target` is the body that stays and `tools` lists the bodies it is combined with. `keep_tools` says whether they stay too |
| `import` | `file` |
| `plane`, `axis` | `kind` |
| `point` | `at` |
| `sketch`, `fillet`, `chamfer`, `offset_face`, `appearance` | none |

`bodies` lists the bodies that hold a face the feature made, copies of a pattern included. For a combine it is the target.

A sketch also answers with `plane`, `origin`, `x_axis`, `y_axis`, `normal`, `solve` and `profiles` in the form `add_sketch` uses. `plane` is null for a sketch on a face, the axes say where it lies. `solve` can also be `failed`. A sketch that wasn't built has no `solve` and no `profiles`. Its `entities`, `constraints`, the `outline` of its profiles and its dimensions in `values`, with keys such as `d1`, come with the version that has `add_sketch`.

### `get_body`

The faces and edges of one body. This is where refs for sketches, holes, fillets and measuring come from. `kinds` limits the answer to `"faces"` or `"edges"`, `from_feature` to the faces one feature made and the edges beside them. The faces of a copy belong to the feature that drew them and to the pattern that copied them, so both find them. At most 500 of each come back, `more` says how many are left and `offset` starts further on.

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

What the user has selected in the window, in the order they picked it. This is how "this face" gets a ref. Empty when nothing is selected. 100 picks at most come back, the first ones, and `more` says how many are left out. Asking again gives the same 100. `ref` is null for what has no ref: a corner of a body, a line or point of a sketch and a part of an unfinished preview. The `hint` says what it is.

While a tool such as Fillet or Measure holds the picks, `selected` lists those and `note` says which tool has them. Without such a tool there is no `note`. A body the tool holds comes as a body ref. The picks of an old feature that is being edited can lie on faces and edges it has changed since. Those have no ref and the `hint` says so. Planes, axes and points a tool holds aren't listed.

```json example request
{"id": 25, "method": "get_selection", "params": {}}
```

```json example answer
{"id": 25, "result": {"revision": 12, "busy_reason": "The user is in a tool, reads give the design without it", "note": "These are the picks of Shell, which the user has open", "selected": [{"ref": "face:4.0:F4/p0/end", "hint": "top face of Extrude1, flat, 60 x 40 mm, facing +Z"}], "more": 0}}
```

### `measure`

The rows the Measure tool of Kalve shows, each a named number. `main` names the one that matters most, and it comes first. One ref of a face, an edge or a body gives its own facts. Two refs of faces or edges give what lies between them.

```json example request
{"id": 5, "method": "measure", "params": {"a": "face:4.0:F4/p0/side/c11", "b": "face:4.0:F4/p0/side/c13"}}
```

```json example request
{"id": 27, "method": "measure", "params": {"a": "edge:4.0:F4/p0/side/c7|F7/p0/side/c1#2", "expected_revision": 12}}
```

```json example answer
{"id": 5, "result": {"revision": 12, "main": "centers", "rows": [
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

Two holes are two different numbers: `centers` is the spacing of their axes, `gap` the space between their rims. A client passes rows on by `name` as they come and keeps no list of them, since a later Kalve can have more.

| `name` | Unit | Sign | What it is |
| --- | --- | --- | --- |
| `distance` | mm | never negative | Between two points, or square to an endless line or plane. Only for parallel ones |
| `centers` | mm | never negative | Between two parallel axes, of holes, cylinders or circles. 0 when they share one axis |
| `to_center` | mm | never negative | From a line or face to the axis of a round one |
| `step` | mm | never negative | Difference of the radii of two rounds on one axis |
| `height` | mm | never negative | From a rim to a face square to its axis |
| `closest` | mm | never negative | Between the two nearest points of the real shapes. Every pair has it |
| `angle` | deg | 0 to 180 | The opening between the two as they lie. 0 to 90 when one of them is round |
| `other_angle` | deg | 0 to 180 | What is left to 180, so 180 minus `angle` |
| `smallest_clearance` | mm | signed | A pin in a hole: radius of the hole minus radius of the pin minus the distance of their centers. Negative when they overlap, so the pin doesn't fit there. The main row whenever it is there |
| `diameter_difference` | mm | signed | The same pin and hole: diameter of the hole minus diameter of the pin, wherever the pin sits. Negative when the pin is too thick for the hole. It comes right below `smallest_clearance` and has no `from` and `to` |
| `wall` | mm | signed | A hole in a round of the same body: outer radius minus radius of the hole minus the distance of their centers. Negative when the hole breaks through |
| `gap` | mm | signed | The room between two rounds beside each other, or between a round and the edge or face of `to_center`. Negative when they overlap |
| `delta_x`, `delta_y`, `delta_z` | mm | signed | The main distance along the axes, `b` minus `a`. Only when the main row is `centers`, or `distance` from a point or between parallel edges |
| `first_diameter`, `second_diameter`, `first_radius`, `second_radius` | mm | positive | The sizes of `a` and `b`. A radius for an arc under half a turn |
| `diameter`, `radius` | mm | positive | The size of one round face or edge |
| `length` | mm | positive | The length of one edge |
| `depth` | mm | positive | How deep one hole is, or how high one cylinder |
| `area` | mm2 | positive | One face or one body |
| `volume` | mm3 | positive | One body. A surface body has none |
| `size_x`, `size_y`, `size_z` | mm | never negative | The box one body fills |
| `center_x`, `center_y`, `center_z` | mm | signed, a place | The center of one round thing, or the center of mass of one body |
| `x`, `y`, `z` | mm | signed, a place | One point. No ref names a point yet, so no answer has them today |

- A row has `from` and `to` when it lies between two points. A length can come without them, as `diameter_difference` does
- The panel of the Measure tool shows the deltas without their sign, so the user may read 10 where the answer has -10
- Only rows that make sense for the pair are there. `failed` names those Kalve couldn't work out, so a missing number is never silent

### `check_design`

Looks for failed features, warnings, bodies that aren't valid and visible solid bodies that overlap. Touching isn't an overlap. `ok` is true only when nothing is wrong and everything that should be looked at was looked at. `checked` says what that was, in counts:

| Field of `checked` | Counts | What it does to `ok` |
| --- | --- | --- |
| `bodies` | Solid bodies whose validity was checked, hidden ones included | |
| `surface_bodies` | Surface bodies. They are left out of both checks, since they hold no volume | False when one came from a feature meant to give a solid. That body also stands in `invalid_bodies` |
| `hidden_bodies` | Hidden solid bodies. They are left out of the overlaps only | Nothing |
| `rolled_back_features` | Features that aren't built because they lie behind the timeline marker | False unless it is 0 |
| `suppressed_features` | Features that aren't built because they are turned off | Nothing, that was a choice |
| `pairs_given_up` | Pairs of bodies whose overlap Kalve couldn't tell. Each stands in `unchecked` | False unless it is 0 |

All six are always there. A design without bodies has 0 for `bodies` and `surface_bodies` and stays `ok`, so `ok` says nothing about it.

What wasn't checked is listed in `unchecked` as `{"refs": ["body:4.0", "body:9.0"], "message": "..."}` and makes `ok` false. The message tells three cases apart:

| `message` | Meaning |
| --- | --- |
| "No time was left to compare Body1 and Body2" or "No time was left to check Body1" | It counts in `waiting`. The same call goes on with it, see Time |
| "Comparing Body1 and Body2 takes too long" | Given up after a quarter of a second. Another call won't change that until one of the bodies does |
| "Comparing Body1 and Body2 failed: ..." with the reason | The comparison broke. Another call won't change that either |

`unchecked` lists 50 entries at most, a last one without `refs` says how many more there are. Small bodies are compared first.

```json example request
{"id": 6, "method": "check_design", "params": {}}
```

```json example answer
{"id": 6, "result": {
  "revision": 12, "ok": false, "waiting": 0,
  "checked": {"bodies": 3, "surface_bodies": 1, "hidden_bodies": 1, "rolled_back_features": 2, "suppressed_features": 1, "pairs_given_up": 1},
  "failed": [{"ref": "feature:5", "name": "Fillet1", "message": "The radius is too large for the picked edges"}],
  "warnings": [],
  "invalid_bodies": [{"ref": "body:4.0", "name": "Body1", "message": "The body isn't a valid closed solid"}],
  "overlaps": [{"a": "body:4.0", "b": "body:9.0", "volume": 12.5, "min": [1.0, 1.0, 0.0], "max": [2.0, 2.0, 3.0]}],
  "unchecked": [{"refs": ["body:4.0", "body:10.0"], "message": "Comparing Body1 and Body3 takes too long"}]
}}
```

### `render_view`

A picture that leaves the user's camera alone. `direction` is `front`, `back`, `left`, `right`, `top`, `bottom` or `iso`. `bodies` limits what is drawn. The picture always holds all of it. Width and height are 64 to 2048 and 1024 x 768 when left out. `direction` is required, all visible bodies are drawn when `bodies` is left out.

```json example request
{"id": 8, "method": "render_view", "params": {"direction": "iso", "bodies": ["body:4.0"], "width": 1024, "height": 768}}
```

```json example answer
{"id": 8, "result": {"revision": 12, "mime": "image/png", "width": 1024, "height": 768, "data": "iVBORw0KGgo=", "direction": "iso", "bodies": ["body:4.0"]}}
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
{"id": 10, "error": {"code": "would_break", "message": "Fillet1 failed: the radius is too large for the picked edges. Nothing was changed", "hint": "Try a radius below 1.5 mm", "revision": 13, "data": {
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
