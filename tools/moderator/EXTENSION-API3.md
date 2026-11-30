# Noctis Moderator host API 3

API 3 extends the existing independent Ed25519-signed extension, not the
access grant. API 1 and 2 packages still work. Older clients reject API 3
packages and keep their existing compatible package.

## Matchers and actions

Add optional `word_matchers` to the existing signed JSON payload. Entries have
a stable `id`, bilingual `title`, optional bilingual `help` and a bounded
boolean `condition`. The client displays these modes in the word-rule picker.
For example:

```json
{"id":"exact-case","title":{"en":"Exact, case-sensitive","ru":"Полное, с учётом регистра"},
 "condition":{"eq":[{"trim":[{"event":"message"}]},{"trim":[{"event":"trigger"}]}]}}
```

A matcher receives only message text, the configured trigger, and event
source (`message` or `held`); it must reference both message and trigger.
It cannot choose a user, read other data, change a rule, or perform an action.
Matcher evaluation is deterministic. In addition to API 2 expressions, API 3
has `fold`, `trim`, `length` (unary), `contains-case`, `starts-with`,
`ends-with`, `whole-word`, `all-words`, `any-word` (binary). Word boundaries
are Unicode-aware. No regular-expression programs, loops, scripts or I/O.

The existing `reward_actions` array can define a word-rule action with
`sources: ["message"]`, `["held"]`, or both. Such definitions appear in the
word action picker and can use existing typed parameter forms. API 3 adds
`ban` and `delete` to the approved outcomes. The host restricts deletion to
a normal chat message with an exact UUID; a held message permits only a
timeout or permanent ban. The host verifies the actor, channel, target,
protected roles, event freshness, dry-run and deduplication. An action has
at most one outcome and cannot redirect the target or issue a request.
Channel rewards retain the standard mute/unmute UI policy; module actions
cannot silently reactivate disabled legacy reward presets.

Labels `word_hint`, `word_pattern`, `word_match_mode`, `word_substring`,
`word_whole`, `word_exact`, `word_all`, `word_ban`, `word_delete` can be
localized independently. Existing native tab order, help pages, and action
fields remain configurable. The user explicitly chooses any new matcher or
action; a package cannot create or enable moderation rules.

Store stable IDs in rules. If a matcher/action is removed the stored rule
is unavailable rather than falling back to a broader substring. Older hosts
see custom matcher rules disabled. Revisions are monotonic; rejected
packages leave the current version, and activation is deferred until editing
windows close. Pending actions recheck the module revision.

## Local development and compatibility

Build the host once with API 3, then make versioned, signed definitions using
the existing `sign-extension.py --spec ... --output ...`. This operation
only creates a local package. Do not publish a new API 3 package until
the compatible public client is released and the owner approves distribution.
The new host checks `moderator/extension-api3.json` first and uses
`moderator/extension.json` as a legacy fallback until the new track exists.
Keep the latter intact for old clients. Both tracks use the same signature
and monotonically increasing revision checks. Once API 3 has been activated,
a fallback or local import cannot replace it with an earlier host API.
Keep identifiers of existing definitions stable and use additive changes for
new modes. New kinds of input events, new Twitch API capabilities, or native
UI widget types outside this finite host interface still need a client update.
