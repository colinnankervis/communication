# Resume-token (communication)

Companion to protocol `docs/architecture/resume-token.md`.

## Validation

On `PROTO_VIEW_COMMAND`:

- Reject if `token_len` is 0 or greater than `PROTO_RESUME_TOKEN_MAX`
  (`PROTO_VIEW_REJECT_BAD_FIELD`).
- Otherwise copy the token bytes into the queue slot.

## Echo

- On `PROTO_VIEW_RESULT` (after simulation applies the slot), copy the
  token from the slot onto the RESULT.
- On `PROTO_VIEW_REJECT` (admission failure), copy the token from the
  command onto the REJECT.

## Done

- Zero-length token is rejected.
- Non-empty token is stored and echoed on both RESULT and REJECT.
