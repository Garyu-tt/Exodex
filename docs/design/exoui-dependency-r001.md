# R001 dependency decision record — proposed, not accepted

Scope: source-level integration audit for #1, not a native build of Exodex. Inspected authorized ExoUI source and existing PR evidence on 27 December 2026. This report deliberately does not reproduce private library source, assets or artifacts.

## Candidate pins and observed evidence

| Candidate | Exact source | Why relevant | Verified evidence / limits |
| --- | --- | --- | --- |
| Companion 0.5.0 reference | [EmergMesh #1576](https://github.com/Garyu-tt/EmergMesh/pull/1576), 4be6f012ab45310113a9019e81b32fd0b968196f | Product's approved visual direction; explicit native widget/host dependency on ExoUI #18, no embedded browser | Existing consumer reports actual Windows UI evidence; applies to that consumer, not Exodex. Its own packaging historical receipts require particular care with private dependency. |
| Desktop baseline | [ExoUI #18](https://github.com/Garyu-tt/ExoUI/pull/18), 4f3e8574b35e54a92d57394614549f7d5d61830c | C++20 portable Widgets, optional Win32 host, five-section shell, focus/input/themes | Open Draft; base integration conflict. Existing candidate, not released. |
| Graph baseline | [ExoUI #25](https://github.com/Garyu-tt/ExoUI/pull/25), 09c3abd4ce470fc8b1204d856c7a49240a53d714 | Adds graph component, input and motion refinement | [Hosted native candidate check](https://github.com/Garyu-tt/ExoUI/actions/runs/50401369004) reports success. Claude reports 7/7 local Linux CTest. Neither proves an Exodex Windows UI. |
| Adaptive context panel candidate | [ExoUI #39](https://github.com/Garyu-tt/ExoUI/pull/39), 70b44f5068d43095f5743420aec246d1f3399da5 | Directly stacked on #25; reusable user/content/section width, collapse/pin policy, animated dock/overlay transition | [Hosted native candidate check](https://github.com/Garyu-tt/ExoUI/actions/runs/50413486002) success; upstream reports new layout checks. Native Exodex input/geometry still open. |
| Focus correction candidate | [ExoUI #42](https://github.com/Garyu-tt/ExoUI/pull/42), 0d94b951fb75d8480a8894b3b4d0c0ccb6deff8f | Separate Surface stack atop #37; fixes lost focus and hidden capture; useful to evaluate after basic shell | [Hosted native candidate check](https://github.com/Garyu-tt/ExoUI/actions/runs/50414675938) success, but full shared corpus has unresolved failures and skips. Do not treat it as a drop-in combination with #39. |

All cited desktop candidate PRs remain draft. Hosted workflow success is not source release approval, full-corpus success, or actual Windows/physical input acceptance of Exodex.

**Recommendation:** preserve #25 as an exact control. For the first native interactive shell evaluate #39 at its exact pin, since the required user-resizable context panel already has a reusable policy there. Do not independently implement its geometry/motion in Exodex. Record a reviewed dependency lock only after the real consumer can build and pass baseline tests. If #39 cannot be consumed, qualify #25 with its native shell geometry and explicitly defer the adaptive feature, rather than substitute a copied renderer. Focus fixes from #42 require a separate compatibility evaluation, not an assumed stack combination.

## Feature ownership and gaps

| R001 feature | Existing authorized library capability | Exodex responsibility / gap |
| --- | --- | --- |
| Five roots and themes | Shared native navigation and shell, light/dark | Define five IDs/labels and routing. Do not introduce app-local nav semantics. |
| Context panel resize, pin, collapse | #25 default responsive geometry; #39 configurable adaptive context policy and transition, retains user intent | Store per-section preferences. Actual geometry derives from the library, not hardcoded custom rail widths or alternate animation. |
| Right inspector / bottom tray | Generic primitives / scopes / scrolling, not proof of two arbitrary dockable panels | Compose authorized controls. Explicit close and focus return; assess reusable splitter/inspector if existing policy is inadequate. No extra root. |
| Explorer / chat rows | Shared scroll containers and table/controls; a table's row clipping is not a tree or variable-height timeline | Product builds viewport slices with stable IDs and estimated/measured row heights; seek shared virtual tree/timeline primitive only if measured need. |
| Composer | Native text editing including multiline option, explicit submit callback and IME support | Draft, queued sends and attachment/provider/capability selection are domain state. Rich Markdown/code, multimedia and full accessible transcript require separate qualification; use plain text fallback first. |
| DAG graph | Graph canvas with camera, filtering, grouping/collapse, stable selection, compact keyboard region and layout serialization; generic non-DAG auto-layout | Product owns authoritative graph, branch ancestry, typed semantic relationships, merge preview and evidence. Project filtered visible IDs only. Do not encode semantic relationships as network quality data. Directional semantics must be readable through source/target labels even before directed edge rendering. Generic layered placement, visible arrows, mini-map, comparison and explicit activate-to-source require design/prototype review; no independent graph renderer. |
| State restoration | Component focus/scroll/graph layout primitives | Versioned app settings with authorized restored IDs, branch-scoped drafts, layout-only graph state. No token or private message body in the persisted layout. |
| Accessibility | Semantic descriptors and focus contracts | Validate keyboard and device input. Windows screen reader / real UIA, physical touch and gamepad not established by portable descriptors. |

### Correction to interface-r001
The numerical breakpoints and dimensions in the initial design are aspirations, not a new layout system. At the first test, prefer the exact candidate library's native breakpoints and measured geometry, with #39 user/section policy where available. If a requirement cannot be met, propose one compatible library extension and test existing consumers. The root rail is always five entries; small-view overlays do not create new sections.

## Consumer qualification handoff (#2)
1. Obtain a separately authorized clean ExoUI source checkout or installed package. Check revision and worktree; a hash alone cannot establish clean inputs. Build the native consumer with the actual ExoUI::Widgets and appropriate host, using CMake >=3.24/C++20. No online fetching of a private moving branch from CMake. A portable target cannot prove a Windows graphics host.
2. Report the dependency exact SHA, host/compiler, source provenance and clean-tree verification. Test configure failures for absent or wrong revision: never silently replace the library with a mock or downloaded copy. Public workflow must remain keyless for untrusted inputs; never include private sources, build archive/source bundle, credentials or logs that might expose them. Closed qualification may use authorized infrastructure only; private code remains private. No changes to access settings as part of this design.
3. Start with UI01-04 of the design matrix: actual five-section root navigation, focus not activation, overlay-close focus restore, resize and input correspondence; large-tree/timeline/graph fixture with bounded visible work. Test against exact candidate, record supported/unsupported features and include actual host capture separately from offscreen output.
4. Compare #25 control with #39 candidate for narrow layout, pin vs manual close, auto-collapse hysteresis, reversal of resize transition, pointer ownership across overlay/dock change, and reduced-motion/idle settled state. A failure must be a documented blocker, not an app-local workaround.
5. Record idle CPU/RSS, constructed visible rows, frame CPU and actual present path, test counts/commands; no synthetic-to-hardware or API-to-visual acceptance promotion.

No code from the private dependency has been copied. No Exodex executable, native test or physical UI result exists at this stage.
