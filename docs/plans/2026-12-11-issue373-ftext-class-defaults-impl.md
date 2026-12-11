# Issue 373 — Implementation guide

**Design:** `2026-12-11-issue373-ftext-class-defaults-design.md`

## Slice order and ownership

| Order | Slice | Files | TDD test first |
|---|---|---|---|
| 1 | Export-text import and value-less String Table descriptors | `Source/CortexCore/Private/CortexSerializer.cpp`, `Source/CortexCore/Private/Tests/CortexSerializerTextTest.cpp` | `Cortex.Core.Serializer.TextDescriptor.*` |
| 2 | Refusal detail in `set_class_defaults` | `Source/CortexBlueprint/Private/Operations/CortexBPClassDefaultsOps.cpp` | `Cortex.Blueprint.Issue373.*` (asserted via a malformed descriptor) |
| 3 | Command route proof | `Source/CortexBlueprint/Private/Tests/CortexBPIssue373Test.cpp` | `Cortex.Blueprint.Issue373.*` |
| 4 | Docs and version | command description, system doc, version sites | inspection |

Single owner (shared serializer semantics plus the consuming command); no concurrent edits.

## Slice 1 — `CortexSerializer::NormalizeTextDescriptor`

1. In the anonymous namespace of `CortexSerializer.cpp`, add:
   - `StartsWithLocalizationExportMarker(const FString&, const TCHAR* Marker)` — case-sensitive
     marker, optional whitespace, then `(`.
   - `ImportLocalizationExportText(const FString&, FText& OutText, FString& OutError)` — requires a
     `LOCTABLE` or `NSLOCTEXT` marker, calls the public
     `FTextStringHelper::ReadFromBuffer(*Trimmed, OutText, nullptr, nullptr, true)` (complex parse
     first; `bRequiresQuotes=true` makes the raw-string fallback unreachable), and requires full
     consumption. Produces a specific error that names export text on a parse failure or trailing
     content.
2. In the bare-string branch, attempt the import first. On success, set
   `OutDescriptor = FCortexSerializer::TextToJson(OutText)` (canonical shape) and return. On a
   non-empty error, append it to `OutErrors` and return false. Otherwise keep the literal path.
3. In the object branch, read `source_kind` before `value`. `literal` keeps the required-value
   contract. `string_table` validates `string_table.table_id`/`key`, builds the reference with
   `FText::FromStringTable`, and fills a missing `value` with the resolved display text.
   A present non-string `value` is refused with "must be a string".
4. Keep the historical `{value, string_table}` shape working (it is a `string_table` descriptor with
   a supplied value).

## Slice 2 — `set_class_defaults` refusal detail

In `SetSingleClassDefaults`, when `JsonToProperty` fails, join the collected `SetWarnings` and add
them as `Details->SetStringField(TEXT("reason"), Joined)` when non-empty. Do not change the error
code or the message. This makes malformed descriptor refusals diagnosable while keeping the
reported `LOCTABLE` workflow accepted.

## Slice 3 — Command route proof (`CortexBPIssue373Test.cpp`)

Fixture: a generated Blueprint subclass of `ACortexBPEchoContractActor` (owns `EchoText`), created
in `/Game/Temp/` and retired like the other issue tests; `compile: false`, `save: false` so the
assertions observe only the mutation contract. A transient `UStringTable` provides a resolvable
source string for the canonical `value`.

Tests (every assertion carries a per-form label so a merged run still attributes failures):

1. `Cortex.Blueprint.Issue373.SetClassDefaultsText`: sets `EchoText` to
   `LOCTABLE("<table id>", "PayKey")` and then to the value-less
   `{source_kind: "string_table", string_table: {table_id, key}}` descriptor. For each form, asserts
   the CDO's FText is table-backed with the same `table_id`/`key` via
   `FTextInspector::GetTableIdAndKey`, the response `new_value` echo reports
   `source_kind: string_table`, and `get_class_defaults` readback for `EchoText` reports
   `source_kind: string_table` with matching identity and resolved value.
2. `Cortex.Blueprint.Issue373.MalformedExportText`: sets `EchoText` to
   `LOCTABLE("<table id>")`; asserts `TYPE_MISMATCH`, that `details.reason` mentions export text, and
   that the seeded default (`abc`) is unchanged and still not table-backed.

## Slice 4 — Docs and version

- Update the `set_class_defaults` command description with the two accepted FText spellings.
- Update `docs/systems/cortex-blueprint.md` (CortexSandbox parent; separate scoped commit) only if
  the command contract text is the system doc's responsibility for this issue. The plugin design and
  implementation docs above are the primary record.
- Version bump per repository policy: `UnrealCortex.uplugin` (`Version` +1, `VersionName`),
  `README.md` status line, `MCP/pyproject.toml`, then `uv lock` in `MCP/`. The bump is its own
  `chore(release)` commit after the focused module runs and the clang gate pass.

## Verification commands

```bash
# Plugin + project build (from CortexSandbox root)
export DOTNET_ROOT="$UE_58_PATH/Engine/Binaries/ThirdParty/DotNet/10.0/win-x64"
export DOTNET_MULTILEVEL_LOOKUP=0
export DOTNET_ROLL_FORWARD=LatestMajor
"$UE_58_PATH/Engine/Binaries/DotNET/UnrealBuildTool/UnrealBuildTool.exe" CortexSandboxEditor Win64 Development \
  -Project="$(pwd)/CortexSandbox.uproject" -WaitMutex -FromMsBuild

# Focused automation
powershell.exe -NoProfile -ExecutionPolicy Bypass -Command \
  "& { Set-Location 'cli/Testing'; .\RunTests.ps1 'Cortex.Core.Serializer.TextDescriptor+' }"
powershell.exe -NoProfile -ExecutionPolicy Bypass -Command \
  "& { Set-Location 'cli/Testing'; .\RunTests.ps1 'Cortex.Blueprint.Issue373+' }"
```

Then the full `Cortex.Core+` and `Cortex.Blueprint+` filters to prove no regression,
`bash cli/lsp/generate-compile-commands.sh` (a source file was added), and
`python cli/clang/clang-syntax-check.py` for the touched plugin files.
