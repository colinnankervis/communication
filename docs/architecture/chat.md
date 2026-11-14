# Chat (communication)

Accept a CHAT frame from the client socket and post it unchanged to the comm→message ring.
On receipt from the message→comm ring, deliver the text frame to the destination client or agent socket.
The old SAY hack is removed.
No interpretation of scope; routing is the message process.
