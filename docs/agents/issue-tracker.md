# Issue tracker: GitHub

Track issues and specs in [AFCMS/ProtoEngine](https://github.com/AFCMS/ProtoEngine/issues). Run `gh` from the checkout and use `--repo AFCMS/ProtoEngine` for issue commands to keep them scoped to this repository.

## Tickets

- **Publish**: `gh issue create --title "..." --body-file <file>`. Put multiline bodies in a file to preserve formatting.
- **Fetch**: `gh issue view <number> --json number,title,body,labels,comments`.
- **List**: `gh issue list --state open --json number,title,body,labels,comments`, with `--label` or a different `--state` as needed.
- **Comment**: `gh issue comment <number> --body-file <file>`.
- **Label**: use `gh issue edit <number> --add-label <label>` or `--remove-label <label>` and the [triage mapping](triage-labels.md).
- **Close**: post the explanation as a comment, then run `gh issue close <number>`.

## Relationships

- **Parent**: use GitHub sub-issues (`gh issue create --parent <parent>` or `gh issue edit <parent> --add-sub-issue <child>`). If sub-issues aren't available, put `Part of #<parent>` at the top of the child body.
- **Blocking**: use GitHub issue dependencies (`gh issue create --blocked-by <blocker>` or `gh issue edit <child> --add-blocked-by <blocker>`). If dependencies aren't available, put `Blocked by: #<number>` at the top of the child body. A ticket is unblocked when every blocker is closed.
- The relationship flags require `gh` 2.94+. On older versions, use the native relationships in the GitHub UI rather than switching to body text solely because a CLI flag is missing.

## Pull requests

**PRs as a request surface: no.** Set this to `yes` to include external PRs in triage. If enabled, use `gh pr view`, `gh pr diff`, `gh pr comment`, `gh pr edit`, and `gh pr close` for PRs.

## Wayfinding

- Use one issue labelled `wayfinder:map` for Notes, Decisions-so-far, and Fog.
- Link tickets as sub-issues and label them `wayfinder:<type>` (`research`, `prototype`, `grilling`, or `task`). If sub-issues aren't available, list the children in the map's task list and link back from each child.
- Work on the first open, unassigned child with no open blockers, in map order. Claim it with `gh issue edit <number> --add-assignee @me` before starting.
- To resolve a child, comment with the outcome, close it, and add a short summary and link to Decisions-so-far.
