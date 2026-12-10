# Issue 343 implementation guide

Design: [2026-12-10-issue343-blueprint-tool-consistency-design.md](2026-12-10-issue343-blueprint-tool-consistency-design.md).

## Steps

1. **Red:** new tests
   - `Source/CortexGraph/Private/Tests/CortexGraphIssue343Test.cpp`
     - `Cortex.Graph.Issue343.PatchHash.ExecutionFlagsIgnored`: a dry run with `compile: true, allow_noop: false` returns `validation_hash`; applying the same edit with `compile: false, allow_noop: true` succeeds; a changed edit still fails `STALE_PRECONDITION`.
     - `Cortex.Graph.Issue343.AddNode.SelectorForms`: `owner_class` + agreeing combined `function_name` adds the node; `owner_class` + an equivalent `variable_class` spelling is not a conflict; a disagreeing owner and a malformed combined selector are refused with both field names.
     - `Cortex.Graph.Issue343.GetSubgraph.Summary`: `detail=summary` returns nodes without pins plus edges by default, `include_edges=false` suppresses them, `detail=full` keeps pins, an unknown detail is refused naming `detail`.
   - `Source/CortexReflect/Private/Tests/CortexReflectIssue343Test.cpp`: `Cortex.Reflect.Issue343.ClassPathForms` resolves package, object and `_C` forms of one Blueprint class through `class_detail` and `find_usages`. Follow-up `Cortex.Reflect.Issue343.SuffixPathForms` does the same for a Blueprint whose package and asset name both end in `_C`.
   - `Source/CortexBlueprint/Private/Tests/CortexBPIssue343Test.cpp`: `Cortex.Blueprint.Issue343.InterfacePathForms` adds an interface through the package path, removes it through the `_C` and Blueprint object paths; follow-up `Cortex.Blueprint.Issue343.SuffixPathForms` adds and removes an interface whose package and asset name both end in `_C` through both asset forms; `Cortex.Blueprint.Issue343.ClassDefaultsNone` sets an object variable to a real asset and then to `"None"`, expecting a null default without warnings.
   - `Source/CortexCore/Private/Tests/CortexSerializerObjectPropertyTest.cpp`: `Cortex.Core.Serializer.ObjectPropertyNone` covers hard object, class, soft object and instanced object properties.
2. **Green:**
   - `CortexGraphPatchOps.cpp`: add `ComputePatchValidationHash` and `VerifyExpectedPatchValidationHash`, strip `compile`/`allow_noop`/`save`, replace the seven shell digests and all eight mismatch refusals.
   - `CortexGraphSymbolResolver.cpp`: parse a combined selector into owner/member; compare supplied owners by resolved `UClass` through `ResolveSameOwnerClass`, which reports a not-found/ambiguous class instead of a conflict; name the fields in refusals.
   - `CortexReflectOps.cpp` (`FindClassByName`): resolve `_C` paths as `UClass`; for package paths scan the package with `CortexEngineCompat::ForEachObjectWithPackage`; for an object path resolve exactly `FPackageName::ObjectPathToObjectName` and refuse a wrong name; list accepted forms in the not-found error.
   - `CortexBPClassSettingsOps.cpp` (`ResolveInterfaceClass`): same package/object/`_C` resolution (skipping `/Script/` native paths), a wrong object name is refused, and `NOT_INTERFACE:` keeps the `INVALID_OPERATION` mapping; errors name `interface_path` and forms.
   - `CortexSerializer.cpp` (`JsonToProperty`): treat `"None"` as null for object/class, soft object/class and instanced references; name the property in remaining failures.
   - `CortexGraphTraceOps.cpp` (`GetSubgraph`): validate `detail`, serialize summary nodes without pins, default edges on in summary, echo `detail` on container responses.
3. **Schema:** declare `detail` on `graph.get_subgraph` in `CortexGraphCommandHandler.cpp`; update the `graph.get_subgraph` suggestion in `MCP/src/cortex_mcp/response.py`; after a live editor run, refresh `MCP/tests/fixtures/capabilities_cache_full.json` and regenerate `_fallback_generated.py` with `scripts/sync_fallback.py --from-fixture`.
4. **Docs:** issue 343 design/impl, `docs/systems/` entries for graph/reflect/blueprint, verification report, toolkit reference (`graph.get_subgraph` detail, class-path forms, `"None"`), README status line, version bump.
5. **Verify & ship:** focused suites (`Cortex.Graph+`, `Cortex.Reflect+`, `Cortex.Blueprint+`, `Cortex.Core+`), Python MCP tests, live smoke of the changed commands, review, PR, merge, close issue.
