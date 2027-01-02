# Changelog

Notable changes per release. The format follows [Keep a Changelog](https://keepachangelog.com/en/1.1.0/) and versions follow [Semantic Versioning](https://semver.org/) as described in [CONTRIBUTING.md](CONTRIBUTING.md#versions).

## [Unreleased]

### Added

- `--import-batch` command line mode measures STEP import, save, reopen and export over folder
- Right Orbits, Ctrl Pans mouse scheme with marking menu on middle click
- Dimension labels move by dragging, as one undo step
- Copy Details in About for bug reports
- Help, Open Sample opens dodecahedron as untitled copy
- Light theme. Follows system setting by default, Preferences switches it live
- Concentric sketch constraint joins centers of two circles or arcs
- Dimension and handle value boxes offer last five typed values from dropdown or Alt+Down
- Lines and box selections drag as a whole in sketches
- Move takes typed X and Y offsets for selected sketch geometry
- Timeline right click offers Edit Profile Sketch and Find in Browser
- Hovering timeline feature highlights bodies it shaped
- Slot, Center Point Slot and Overall Slot tools in sketches
- Offset tool copies sketch curves at a distance and keeps copy linked to its source
- Project tool brings model edges, vertices and flat faces into sketch, where they follow model
- Parameters dialog under Edit names values such as `w = 40 mm`
- Value fields and sketch dimensions take parameter names and expressions such as `w * 2`
- Concentric constraints show badge in sketches
- On macOS, `.k137` files show Kalve 137 icon and open from Finder
- Designs save element visibility state
- New view draws in software when no graphics card can start, with notice in status bar
- Beta: AI agents and other local programs can read open design through local socket. Off until switched on under Preferences, Agents. Status bar says when one is reading
- Combine joins body with others, cuts them out of it or keeps what they have in common

### Changed

- Fillet, Chamfer, Shell, Press Pull, Move, Combine and Appearance have their own Modify menu and stand together in toolbar
- Typed value in panel or at arrow previews after short pause instead of at every key
- Create Sketch shows plane under cursor in gold and status bar names plane or face click would take
- Open Design takes STEP files too and starts new design from them
- Kalve 137 starts with new view. Start with `--view old` to use old view
- Middle button pans and Shift with it orbits by default. Mouse scheme picked in Preferences stays
- Finishing sketch returns view to where it was before
- Look at sketch plane preference has clearer name
- Editing dimension opens value box in place of its label
- About shows version and license, with graphics details in Copy Details
- Close prompts say Don't Save instead of Discard
- Repeat runs last command available in current mode
- Window and crossing selection over large imports takes about a second instead of minutes
- Large STEP imports show up sooner since faces are meshed in parallel
- STEP import makes solid from watertight surface when it is only shape in its part
- View cube is a shaded rhombicuboctahedron with larger edge and corner targets
- View cube parts stand apart in both themes, with larger labels and solid gold hover
- View cube in new view has soft lines between its parts and around its outline
- Toolbars switch to small icons without labels in narrow windows, so every tool stays in reach
- Finish Sketch stays visible in narrow windows, next to a button for tools that don't fit
- Viewport lines and grid labels follow display scaling
- Design with imports is one file to rename, copy or mail, with its imported shapes packed inside
- Designs save in newer file format that 0.1.0 can't open. Designs from 0.1.0 don't open, message names their format
- New Extrude or Revolve joins when it touches a body and makes new body when it touches none, until operation is chosen by hand
- Measure shows one main number with its name and the rest below. Holes count from their centers and flat faces as planes, with closest points as second number
- Measure starts with faces and edges that are already selected
- Measure takes angle where two faces or edges meet, so chamfer on rim of pocket shows 135°. Angles with holes and cylinders go from 0 to 90°
- Measure shows smallest clearance and diameter difference for pin in hole. Smallest clearance and gap are negative when parts overlap
- Measure shows wall only where material lies between two rounds and step for two holes on one axis
- Measure keeps center to center for holes on one axis. Hole stored in two halves measures as one
- Measure finds real closest distance on free-form faces, where it could be too large before
- Measure answers at once for faces with thousand holes instead of holding window for minutes

### Fixed

- Closing Recover Design prompt keeps autosave
- Recovered design stays recoverable after another crash until it is saved or autosaved again
- Recover Design shows when design was saved again after its recovery and doesn't suggest Recover then
- Every unsaved design from crash is offered at next start, newest first
- Design opened from file manager during recovery waits and asks before it replaces recovered one
- Status bar shows when autosave fails and autosave tries again
- Status bar shows when Save could not keep version before it
- Unsaved work is autosaved when system signs out
- Close, New and Open ask before they drop open tool that has result. Save names tool it leaves out
- Recovery files that can't be read are kept and reported instead of deleted
- Design given at launch asks before it replaces unsaved changes
- Save asks before it replaces design file that changed outside window and keeps that file as version
- Save asks for new place when design file was moved, renamed or its drive is gone
- Close, New and Open ask when saved design file is gone or was changed outside window
- New design under name of renamed one starts with its own version history
- Design that is damaged or gone offers its kept versions when opening fails
- Kept version opened by hand is a copy, so Save no longer writes over it
- Save As and Export ask before they replace file when Kalve 137 adds ending to typed name
- STEP files import with any letters in name
- Opening damaged design or file of another kind shows plain message
- Design with value out of range opens and the feature that holds it fails with allowed range
- Save checks that design can be opened again before it replaces file
- STL exports to folders and files with any letters in name
- Log file is written with any letters in Windows user name
- Default buttons are highlighted, including Save Zip and Restore
- Box selection in Perspective ignores bodies behind camera
- Sketch lines on grid plane no longer flicker against grid lines
- Sketch circles and arcs look round when they fill window
- Body edges and their selection highlight on grid plane no longer look dashed
- Later features stay on their face or copy when profile or body is removed from Extrude, Revolve or Move
- Features stay on face they were made on when earlier pick is removed or pattern changes
- Cut from face sketch goes into body
- Line tool angle box stays clear of line
- Undo in open sketch stops where sketch was opened instead of taking back earlier features
- Status bar hint returns after menu closes
- Dialogs show only close button
- Third-Party Notices open wider
- File dialogs start in last used folder when no project is open
- Dialogs and first window fit on small screens
- Long selections in feature panels scroll instead of pushing OK out of view
- Report a Problem notes missing crash report or unsaved design instead of disabling its checkbox
- Dimension lines keep their contrast over light faces
- Marking menu list sits lower and skips disabled and duplicate recent commands
- Clicking dimension label edits it without moving mouse first
- Autosave no longer risks damaged recovery file when shapes change while it writes
- Volume, area and center of mass are right for bodies extruded or revolved from splines, where volume could be a third off
- STEP import keeps parts made of surfaces as bodies to view, move, color and measure
- STEP export keeps names and colors of moved and copied bodies
- STEP import names unnamed parts after their folder or file
- STEP files that name no product open instead of showing error
- Damaged shape file shows message instead of crashing Kalve 137
- Extrude and Revolve follow their sketch profiles when size changes move them
- Sketch on face that was selected first follows that face
- Enter in value box that wasn't edited keeps every digit and parameter formula
- Opened sketch shows shape its parameters give
- Join that touches no body shows warning instead of silently adding second body
- Sketch stays at its last place when its face goes
- Undo and redo name step they changed in status bar
- Panel names hidden bodies that Extrude, Revolve or Hole also changes
- Appearance of faces opens on faces, so next face joins it instead of coloring whole body
- Undo back to last save counts as saved again
- OK in panel and Enter in dimension without change add no undo step and keep redo
- Click where two bodies touch picks from body that was clicked
- Value with more than 100 nested steps shows error instead of crashing Kalve 137
- Number out of range shows error in panels, at arrow and in grid settings instead of changing or being ignored
- Negative Distance in Extrude panel turns direction around as it does at arrow
- Angle dimension shows angle of corner its arc is drawn in
- Click that places angle dimension picks one of four corners at crossing
- Angle typed while drawing line stays as typed in finished dimension
- Angle outside 0 to 180 shows error in dimension box, while drawing line and in parameters
- Sketch that can't be solved takes deletions and new values one at a time
- Warning of sketch that can't be solved shows that it has size from its last edit
- Typed move that constraints hold back shows message and moves nothing
- Fix takes lines and circles that already have constraints
- Measure shows angles up to 180°, so edges that meet at 120° no longer read 60°
- Measure shows distance between parallel faces that aren't opposite each other instead of diagonal
- Measure closes when design changes, so it never shows an old number
- Cut, join or intersect that fails on one body shows error with name of that body instead of skipping it
- Features keep every piece when cut before them splits their edge or face, in Fillet, Chamfer, Shell, Press Pull and Appearance
- Symmetric extrude has no Flip and typed minus keeps features on its caps
- Features stay on top and bottom of Extrude when it changes to Symmetric and back, also with Flip on
- Extrude to both sides through All has no Flip, since it changed nothing
- Color, fillet or pull on one half of split face or edge stays on that half when its cut is suppressed and comes back
- Pick on one half that is cut away stays lost until that half is back, instead of moving to another piece without message
- Pick on one half fails with message instead of moving to other half without one when cuts move while its feature is rolled back
- Cut, join or intersect that reaches body that is no closed solid leaves it as it is, says so and changes other bodies
- Features stay on walls and edges of cut or hole when its body is joined with another one
- Holes keep their place without warning when height of plate changes and cut splits its face later
- Feature on wall that is gone shows error instead of moving to wall of another body after they are joined
- Features find their picks again on free-form faces and edges, such as on imported parts
- Adding to body in large imported design no longer freezes window
- Join no longer takes in far body that imported file stored inside out
- Volume, area and center of mass are right for bodies with free-form faces, where they were up to 2 % off
- Import turns solid that file stores inside out. Solid with no clear inside comes in as surfaces with notice instead of showing wrong volume
- Notice after import reports when file brought in no solid
- Face that Press Pull moves below grid keeps its color instead of fading under grid
- Hovered face shows beside preview in light theme

## [0.1.0] - 2026-11-11

First public release for 64-bit Windows.

### Added

- Projects as local folders and designs as `.k137` files with version history and autosave
- Sketches with lines, arcs, circles, rectangles, polygons, trim, fillet, mirror and construction geometry
- Geometric constraints and driving dimensions solved by PlaneGCS
- Dimension labels placed by a second click, with a live preview of the typed value
- Two-point dimensions that measure horizontally or vertically depending on where cursor leaves
- Sketches on construction planes and body faces that follow the face after upstream edits
- Extrude with distance, symmetric, To Object and All extents and taper angle
- Revolve, fillet with several radius sets, chamfer, shell, hole, pattern, move and press pull
- Face and edge picks stored as topological names so features rebuild after upstream edits
- Window and crossing selection that skips hidden edges
- Construction planes, axes and points
- Feature timeline with edit, suppress, roll back and undo
- STEP import and export with assemblies and colors and STL export
- Exported STEP files name Kalve 137 as the originating system
- Problem reports zipped from Help with log and crash data
- Third-party notices in Help, About and in release zip
- Dodecahedron sample design in `bin\samples`
- `--smoke` command line mode that checks an unpacked copy offscreen

[Unreleased]: https://github.com/kalve137/kalve137/compare/v0.1.0...HEAD
[0.1.0]: https://github.com/kalve137/kalve137/releases/tag/v0.1.0
