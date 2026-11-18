# Inspect request (communication)

Companion to protocol inspect-request.md.

## Forward

On a player socket, a well-formed PROTO_VIEW_INSPECT_REQUEST is
posted to the comm → message ring with the sender's team_id.
The slot is the existing dest header plus the public record.
Dest is the body named by actor_id. Communication does not
interpret kind or token.

A request on an agent socket is not posted.

## Reverse

On pull, write the public frame (no dest header) on the socket
that still owns the body named by actor_id. belief_map is not
a gate. A body that left since the post is dropped. That drop
is the local race and writes no second log row.

## Gates

Flag-clear members still receive the request. Only viewport
traffic is gated by belief_map. Team membership is the SELECT
already run at login.

## What stays

Desire and spontaneous inspect stay on their current paths.
Capability-request and CAP1 are unchanged.
