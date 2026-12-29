# Wiki rules

`docs/wiki/` is what agents read to use Cortex. Every line costs tokens on every read, and a long
page hides the line that matters. The goal of a change is a better page, not a longer one.

## Before adding anything

1. Find the page and the line that already cover the goal. Rewrite that line. Add one only when
   none fits.
2. One fact has one place. Other pages link to it.
3. Changed or removed behaviour changes or removes its text in the same pull request. A trap that
   the code no longer has is deleted.
4. Write what the command list and a schema do not say, and only what was tried in an editor or
   read in the source.
5. Describe the plugin as it is: no issue numbers, versions, dates or change notes.
6. No project names, asset paths of a real project, user folders or logs. The repository is public.

## When a page reaches its budget

Cut or redesign it: merge traps that say the same thing, drop what the errors page or a schema
already says, turn prose into the example. Split a page only when it serves two different goals.
Do not raise a budget or move text elsewhere just to pass the check. Raising a budget needs the
maintainer's approval.

## Pages

- Write a command as `domain.command`, so the check can verify it.
- One page per goal. A new page needs a goal that no page serves, and a link that reaches it from
  `index`.
- Sections: `Use it for`, `Example`, `Comes back`, `Traps`, `Instead of`, `Cost`. Leave out the
  empty ones.

## Check

From `MCP/`:

```
uv run python scripts/check_wiki.py --base origin/main
```

It fails on unknown commands, parameters or error codes, broken or unreachable links, a line
written twice, history notes, and pages over budget. It prints how much each page grew.

## Review

A pull request that changes `docs/wiki/` states the size before and after, and its reviewer
answers two questions besides correctness: what can be removed or merged, and does each page still
serve one goal in the order an agent needs it.
