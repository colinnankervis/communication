# Capability-request (communication)

Companion to protocol `docs/architecture/capability-request.md`.

## Rules

- Accept `PROTO_VIEW_CAPABILITY`. Validate framing and length.
- Reject before parse on bad length or non-printable bytes.
- Hand the bytes to simulation. Do not eval. Do not interpret the form.
- Echo path for RESULT and REJECT is unchanged (token already on those frames).

## Done

- A well-formed packet reaches simulation.
- A malformed packet is rejected without eval.
