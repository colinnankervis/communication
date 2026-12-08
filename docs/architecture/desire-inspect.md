# Desire and inspect (communication)

Companion to protocol desire-inspect.md and message team-maps.md.
Communication posts and pulls. It does not interpret the payload.

## Forward

On a player socket, a well-formed PROTO_VIEW_DESIRE is posted to
the comm → message ring with the sender's team_id.

On an agent socket, a well-formed PROTO_VIEW_INSPECT is posted to
the same ring with the sender's team_id.

The ring slot is the existing chat address header and then the
public record. There is no reject frame. A bad length is consumed
and the socket stays up. A desire on an agent socket, or an inspect
on a player socket, is not posted.

## Reverse

When a slot is pulled from the message → comm ring:

- Desire: write the frame on the public socket that owns the body
  named by to_actor_id. The worker demuxes by that actor_id.
- Inspect: write the frame on the public socket for the player
  account named by to_account.

A pull that names a body or account that is no longer on a live
connection is dropped. Message already drops unreachable; this is
the local race.

## Gates

The team_map flag does not gate desire or inspect. Only viewport
publish and receive are gated. A flag-clear member may still send
and receive these frames.

Team membership is the SELECT already run at login. A re-login is
required to change team.

## What stays

Viewport fan-out is unchanged. This process keeps no local map.
Capability-request and CAP1 are unchanged.
