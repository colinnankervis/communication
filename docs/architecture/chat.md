# Chat (communication)

Accept a CHAT frame from the client socket.
The sender name is replaced with the display name stored at login. That is the profile display name, or the username when the profile name is empty.
A whisper carries a display name. Communication writes the matching connected player's account into `target`. An unknown or ambiguous name is not posted.
The frame is then posted to the comm→message ring.
On receipt from the message→comm ring, deliver the text frame to the destination player socket. World, team, and whisper copies are written only to a login_type 1 slot. A caste socket is not a chat destination.
Say is not a scope. Choosing the recipients is the message process.
