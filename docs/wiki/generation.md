---
domains: gen
---
# AI asset generation

## Use it for
Meshes and textures from a text or image prompt. Needs a provider key set in the editor; `gen_cmd` is absent when the project has no
generation domain.

## Example
```
gen_cmd(command="list_providers")
gen_cmd(command="start_mesh", params={"prompt": "a mossy stone pillar"})
gen_cmd(command="job_status", params={"job_id": "<id>"})
```

Textures: `start_image` and `start_texturing`.

## Comes back
Submit returns a job. Poll `job_status` until `imported` or `failed`; it takes 30 to 180 seconds.

## Traps
- On `download_failed` or `import_failed` call `retry_import`; do not submit again.
- Generation is a paid provider call.
