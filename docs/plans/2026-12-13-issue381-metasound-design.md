# Issue 381: Cortex MetaSound — design

Issue: https://github.com/etelyatn/UnrealCortex/issues/381 (reported against 0.4.92).

## Problem and acceptance

MetaSound is absent from Cortex: an agent can place an audio component and play an existing
asset but cannot build a procedural, parameter-driven sound. MetaSound has an officially
supported programmatic path (the Builder API), so the gap is containable.

Acceptance:

1. Create a loop source with a sine oscillator and one graph input for frequency, compile it,
   and play it.
2. `get_graph` round-trips: export, add one node, export again, only the new node differs.
3. A missing required input is reported by compile with the node and pin named.

## Accepted scope

New editor domain module `CortexMetaSound` (namespace `metasound`, display
`Cortex MetaSound`, version `1.0.0`), ten commands. Nine come from the issue; `add_graph_output`
is added because a created patch with no graph output cannot be consumed by any caller (the
issue lists `create_patch` but no way to give it an output surface).

| Command | Mutates | Purpose |
|---|---|---|
| `create_source` | yes | New `UMetaSoundSource` from a source builder (format, one-shot/loop); saves by default. |
| `create_patch` | yes | New `UMetaSoundPatch` from a patch builder; saves by default. |
| `get_graph` | no | Canonical page graph: nodes, node pins with literals, edges, graph inputs/outputs, pages, fingerprint. |
| `add_node` | yes | Add one or more nodes by class; optional input literals in the same call. |
| `connect` | yes | Add one or more connections. |
| `set_input` | yes | Set one or more node input literals. |
| `add_graph_input` | yes | Add one or more graph inputs (name, data type, default). |
| `add_graph_output` | yes | Add one or more graph outputs (name, data type, optional default). |
| `compile` | no | Structural compile check; returns diagnostics with node and pin, not a boolean. |
| `audition` | no (plays) | Play a source for a bounded window on a real audio component and report whether a generator was created. |

Excluded: page authoring/removal (pages are read and selected, never created), graph variables,
native class interfaces beyond what `add_node` needs, node removal, connection removal, node
location/comment styling, presets, MetaSound presets/parent classes, patch nesting authoring,
asset deletion (Core owns asset lifecycle), and a synthesizer of arbitrary data types (only
bool, int32, float and string literals are accepted; everything else is refused by name).

## Engine API decisions (UE 5.8, read from engine source)

### Creation uses the builder, not hand-built documents

- `UMetaSoundBuilderSubsystem::CreateSourceBuilder(Name, OnPlayOut, OnFinishedIn, AudioOuts,
  Result, Format, bIsOneShot)` creates the source document template (OnPlay input, audio
  output nodes for the format, OnFinished output only when one-shot).
- `CreatePatchBuilder(Name, Result)` creates an empty patch document.
- `UMetaSoundEditorSubsystem::BuildToAsset(Builder, Author, AssetName, PackagePath, Result)`
  creates the asset from the builder's base class through `IAssetTools::CreateAsset` with a null
  factory, copies the builder document into it, injects input template nodes and registers it.
  This is the engine's own supported edit-time path; the issue explicitly forbids hand-building
  `FMetasoundFrontendDocument` nodes.
- `CreateAsset` only creates the package in memory and marks it dirty; it never writes to disk
  (`AssetTools.cpp:1794-1807`). `BuildToAsset` saves only when source control is enabled, so
  Cortex's own `SAVE_NoError` save is the only persistence step; a `create_*` with `save:false`
  leaves a dirty in-memory asset.
- The `Metasound` plugin is already `EnabledByDefault`; `UnrealCortex.uplugin` declares it
  explicitly and registers the new module at `PostEngineInit`.
- Format names map to `EMetaSoundOutputAudioFormat`: `mono`, `stereo`, `quad`, `5.1`, `7.1`.
  `ChannelAgnostic` is hidden by the engine and refused.

### Existing assets use the editor's document builder

`UMetaSoundEditorSubsystem::FindOrBeginBuilding(Asset)` returns the `UMetaSoundBuilderBase` that
owns the asset's document; every mutator uses that builder (node add, connect, literal set,
graph input/output add) so page targeting, ID generation and dependency bookkeeping stay the
engine's. Mutations run inside one `FScopedTransaction` with `Asset->Modify()`, dirty the
package, and are saved only when requested.

`get_graph` reads `asset->GetConstDocument()` directly: no builder is created for a read, so a
read cannot dirty or register anything.

### Node classes resolve through the frontend registry

- `FMetasoundFrontendClassName` full form is `Namespace.Name.Variant` (dot separated).
- `Metasound::Frontend::ISearchEngine::FindRegisteredClass(ClassName, MajorVersion, OutInfo)`
  validates a full class and returns version/access flags. A class without the `Referenceable`
  access flag is refused before the engine can log a warning.
- A bare name (`"Sine"`) is resolved by `FindAllClasses(EResultVersion::All)` filtered on the
  class name (and variant when given). Candidates are deduplicated by full
  `Namespace.Name.Variant` name; duplicate versions of one full name collapse to the highest
  major/minor. Zero full names is `CLASS_NOT_FOUND`; more than one is `AMBIGUOUS_CLASS` listing
  the candidates and their full names. The tool never guesses.
- The resolved class is fetched with
  `INodeClassRegistry::Get().FindFrontendClassFromRegistered(Info.ToRegistryKey(), Class)` to
  validate every requested input pin and its data type before any mutation. Pin names are the
  engine's vertex names (`Frequency`, `Enabled`, ...).

### Pages are explicit

A document owns one graph per page (`RootGraph.GetConstGraphPages()`), each with a `PageID`.
Names come from `UMetaSoundSettings::GetPageName(PageID)`; page operations target the page by ID
through `FMetaSoundFrontendDocumentBuilder::SetBuildPageID`, which also resets a builder left on a
previous page (including the implicit `Default` page that the settings API cannot name).

- Exactly one page: `page` may be omitted.
- More than one page and no `page`: `PAGE_REQUIRED` with the available pages. Never guessed.
- `page` may be a page name or a page GUID; unknown is `PAGE_NOT_FOUND`.
- A read may select a document page by ID even if settings no longer name it; a page targeted
  for a **write** must also be known to `UMetaSoundSettings` so `SetBuildPage` can select it.

### Compile is a structural check with named diagnostics

The frontend exposes no public "compile document and return diagnostics" call. Graph
*validation* lives in the editor-private `Metasound::Editor::FGraphBuilder::ValidateGraph`, and
operator errors surface only when a generator is built. Cortex therefore returns a structural
compile report over the selected page:

- `UNKNOWN_NODE_CLASS` — a node's `ClassID` has no class in the document dependencies.
- `BROKEN_EDGE` — an edge endpoint has no matching vertex.
- `MISSING_REQUIRED_INPUT` — a graph output node input has no incoming edge and cannot be
  satisfied by a literal: every `Audio` output (audio has no literal) and any non-audio output
  whose node literal, class default for the page, class default on any page, and
  `IDataTypeRegistry::CreateDefaultLiteral(TypeName)` are all absent/invalid. The type default is
  the same fallback the operator builder uses, so an unconnected `OnFinished` (Trigger) output of
  a default one-shot source is not flagged. This is the acceptance-3 case; the diagnostic carries
  `node_id`, `node_name` and `pin` (the graph output name, for example `UE.OutputFormat.Mono.Audio:0`).
- `MISSING_GRAPH_OUTPUT` — a source page has no graph output node at all.

`compiled` is true only when there are no errors. Warnings are reported separately (currently
none are emitted). Findings are capped by `diagnostic_limit` (default 200, max 1000) with
`total_count` and `truncated`; the check never mutates.

The final engine acknowledgement remains `audition`: creating a live generator proves the
graph compiled into an operator. `compile` never claims to have built one.

### Audition plays a real source

`audition` requires a `UMetaSoundSource` (a patch has no playback surface), an editor world and a
live audio device (`GEngine->GetMainAudioDevice()`), otherwise `NOT_AVAILABLE`. It runs the
structural compile check first and refuses with `COMPILE_FAILED` plus the diagnostics before any
playback when the page has errors, then creates a transient `UAudioComponent` rooted for the
duration, sets the asset, registers the graph with the frontend
(`UMetaSoundEditorSubsystem::RegisterGraphWithFrontend`) so unsaved edits are heard, plays it,
and creates a `UMetasoundGeneratorHandle` before playback starts.

The command answers deferred on a game-thread ticker: until `seconds` elapse it polls
`UMetasoundGeneratorHandle::GetGenerator()`. At the deadline it stops/destroys the component,
unroots it, and answers `{auditioned, seconds, generator_created, audio_component_id}`. If a
device existed but no generator ever appeared, the result is an `AUDITION_FAILED` error with the
compile diagnostics attached, so a failure is never reported as success. The transition never
blocks the game thread; the deferred transport deadline is `seconds + 5.0`, mirroring the Niagara
compile command.

## Command contracts

Conventions: `asset_path` is required everywhere; asset mutations require
`expected_fingerprint` (the object from a read; it must carry `compiled_signature_crc`),
accept `dry_run` (default false; validates only, no mutation/dirty/save) and `save`
(default false). `create_*` are the only unguarded writes because the asset does not exist yet.
Mutator responses carry `changed` (the number of applied items), echo `dry_run`, list
`saved_packages` when `save:true`, and return the new `fingerprint`; a dry run returns the
validated items with `changed:0` and the unchanged fingerprint. Batches are all-or-nothing:
pre-validate every item, then apply; a late engine refusal cancels the transaction.

### create_source

```
{ asset_path, format?="mono", one_shot?=true, save?=true }
→ { created:true, asset_path, asset_class:"MetaSoundSource", format, one_shot, page, nodes, edges, inputs, outputs, fingerprint }
```

### create_patch

```
{ asset_path, save?=true }
→ { created:true, asset_path, asset_class:"MetaSoundPatch", page, nodes, edges, inputs, outputs, fingerprint }
```

### get_graph

```
{ asset_path, page? }
→ { asset_path, asset_class, format?, one_shot?, page:{name,id}, pages:[{name,id,is_default}],
    nodes:[{id, name, class:{namespace,name,variant,full_name,type}, inputs:[{name,type,connected,default?}], outputs:[{name,type,connected}]}],
    edges:[{from:{node,output}, to:{node,input}}],
    inputs:[{name,type,default?}], outputs:[{name,type}], fingerprint }
```

Nodes and edges keep document order. `id` is the node GUID string; the same node keeps the same
id across reads, so comparing two exports only shows the added node. `type` is the frontend
class type (`External`, `Input`, `Output`, `Variable`, ...). Defaults are JSON values produced
from the node input literal (node literal first, then the class input default for that page).
Literals of unsupported types are omitted rather than stringified.

### add_node

```
{ asset_path, page?, expected_fingerprint, nodes:[{class, inputs?}], dry_run?=false, save?=false }
→ { page, nodes:[{id, name, class:{...}, inputs:[{name,type,value}]}], fingerprint }
```

`class` is a full `Namespace.Name[.Variant]` string, a bare unique class name, or
`{namespace?, name, variant?, major_version?}`. `inputs` values must match the pin's data type:
bool→Boolean, integer→Integer, number→Float, string→String. Any unsupported data type, unknown
pin or mismatched value refuses the whole call with the node class and pin named.

### connect

```
{ asset_path, page?, expected_fingerprint, connections:[{from:{node,output}, to:{node,input}}], dry_run?=false, save?=false }
→ { page, connections:[{from,to}], fingerprint }
```

`node` is a node GUID or its unique name in the page. Format output pins are engine-qualified
(for example `UE.OutputFormat.Mono.Audio:0`). Pre-validation checks node resolution
(ambiguous names are `AMBIGUOUS_NODE`), output/input existence, equal data types, and vertex
access-type compatibility (`FMetasoundFrontendClassVertex::CanConnectVertexAccessTypes`, resolved
from the owning class interface). Any input that already has an incoming edge is
`CONNECTION_EXISTS` with the current edge in the details: `ConnectNodes` would silently replace
that edge, so the tool never rewires an input the caller did not name.

### set_input

```
{ asset_path, page?, expected_fingerprint, inputs:[{node, input, value}], dry_run?=false, save?=false }
→ { page, inputs:[{node, input, value}], fingerprint }
```

### add_graph_input

```
{ asset_path, page?, expected_fingerprint, inputs:[{name, type, default}], dry_run?=false, save?=false }
→ { page, inputs:[{name,type,default}], fingerprint }
```

`type` is a registered MetaSound data type name (`Float`, `Int32`, `Bool`, `String`, ...); only
literal-capable types with a supplied default are accepted. Duplicate names are `NAME_COLLISION`.

### add_graph_output

```
{ asset_path, page?, expected_fingerprint, outputs:[{name, type, default?}], dry_run?=false, save?=false }
→ { page, outputs:[{name,type,default?}], fingerprint }
```

### compile

```
{ asset_path, page?, diagnostic_limit?=200 }
→ { page, compiled, error_count, warning_count, total_count, truncated, diagnostics:[{severity,code,node_id,node_name,pin,message}] }
```

### audition

```
{ asset_path, seconds?=1.0 (0.1..10) }
→ { auditioned:true, seconds, generator_created, audio_component_id, format, one_shot }
```

Deferred: the answer arrives after the playback window and the component is stopped either way.

## Fingerprint

`fingerprint` is `MakeObjectAssetFingerprint(Asset, ContentCrc)` where `ContentCrc` is
`FCrc::StrCrc32` over a deterministic canonical text of the complete document:

- document interface versions (sorted by string);
- every page: page ID, node IDs/class IDs/names/interfaces/input literals, edges, class input
  and output vertices with their per-page defaults.

Editor-only style and node locations are excluded. The CRC covers every page, so a write
targeting one page is still refused when another page changed. `expected_fingerprint` must be
the object from a read; a missing `compiled_signature_crc` is `STALE_PRECONDITION`, and a
mismatch returns `current_fingerprint` in the details.

## Error codes

Shared: `ASSET_NOT_FOUND`, `ASSET_ALREADY_EXISTS`, `INVALID_FIELD`, `INVALID_VALUE`,
`INVALID_OPERATION`, `UNSUPPORTED_OPERATION`, `CLASS_NOT_FOUND`, `AMBIGUOUS_CLASS`,
`NAME_COLLISION`, `STALE_PRECONDITION`, `SAVE_FAILED`, `LIMIT_EXCEEDED`, `NOT_AVAILABLE`,
`EDITOR_NOT_AVAILABLE`, `COMPILE_FAILED`.
Domain codes: `PAGE_REQUIRED`, `PAGE_NOT_FOUND`, `NODE_NOT_FOUND`, `AMBIGUOUS_NODE`,
`PIN_NOT_FOUND`, `PIN_TYPE_MISMATCH`, `CONNECTION_EXISTS`, `UNSUPPORTED_LITERAL_TYPE`,
`AUDITION_FAILED`, `AUDITION_IN_PROGRESS`.

Batches are capped: `nodes` 200, `connections` 400, `inputs` 400, graph inputs/outputs 100;
over the cap is `LIMIT_EXCEEDED` before any mutation.

## Risks and limitations

- The Builder API is explicitly supported since UE 5.3, but this workspace verifies UE 5.8
  only. APIs used here are the public engine surface (no editor-private headers).
- `compile` is structural; operator-level build errors that only a generator produces are
  reported by `audition` (`AUDITION_FAILED` with the structural diagnostics attached). This is
  documented, not silently implied.
- `audition` needs an audio device. Automation runs on `-nosound`, where it answers
  `NOT_AVAILABLE`; audible acceptance is exercised in the live editor.
- Loop/feedback connection validation, graph variables, page creation and node removal are out
  of scope; see `docs/tech-debt/cortex-metasound-tech-debt.md` (parent repo).
- MetaSound assets are only created/edited on the game thread; every command dispatches there
  through the core router.

## Verification plan

- Red/green `Cortex.MetaSound.ModuleLoad` + `Capabilities.Surface` (ten commands, exact params).
- `get_graph` round-trip: create a source, export, add one sine node, export again; removing the
  new node and the `fingerprint` field from the second document equals the first (the fingerprint
  changes by design when content changes).
- Source acceptance: loop source, graph input `Frequency:Float`, sine node with `Frequency`
  default, connect sine `Audio` output to the engine-qualified format output pin (for example
  `UE.OutputFormat.Mono.Audio:0`), compile clean, audition reports
  the refusal on `-nosound` and a created generator in the live editor; the live editor also
  plays the saved asset through a placed audio component.
- Compile acceptance: an unconnected audio output reports `MISSING_REQUIRED_INPUT` with node
  and pin; connecting clears it; an unknown node class and a broken edge are reported.
- Guarded writes: missing/stale fingerprint, dry-run does not dirty, save persists.
- Python non-e2e suite plus `sync_fallback.py --check`; Clang syntax gate on new `.cpp`;
  `Cortex.MetaSound+` green with zero warnings.
