# Ad hoc for PSP2i -- our own, over one connection

Goal (the user's design): everything the game's ad hoc play sends goes over
**one TCP connection per player** (IPv4 or IPv6). Before an ad hoc session a
prompt asks **Host** or **Join**; the host listens, joiners type the host's
address. The host relays between joiners (a star, which is also how PSP2i
itself connects its players, see below).

Sources, and nothing else: **PSP2i's own code** (port/gen, read with
testwork/dis.py, adhoc_game.py, adhoc_args.py) and **pspsdk** (BSD:
src/net/pspnet_adhoc.h, pspnet_adhocctl.h, pspnet_adhocmatching.h and the
library stubs). No emulator code, PPSSPP or Komak's fork, is read or used.

## What the game does (from its code)

PSP2i imports 35 ad hoc functions (testwork/adhoc_game_report.txt). Each is
called from one small wrapper in the game's own ad hoc library at
0x08B87CE8-0x08B8A1C0, whose state is at 0x08EDAD28 (own MAC +0, broadcast
MAC +0x10, group name "GRPNAME0" +0x3C, control handler id +0x30, control
state +0x24 / flags +0x28 / error +0x2C). Above it: game code around
0x08B2B9DC-0x08B2E268 and 0x08C948B8-0x08C97xxx, and a socket layer at
0x08D9A608-0x08D9E0E4 (GameMode/PartyOrg/PartyOrgCtrlPSP.cpp,
Communication/Party.cpp by its strings).

Start (0x08B87CE8): sceNetInit(0x60000, 40, 0, 40, 0); sceNetAdhocInit;
sceNetAdhocctlInit(0x1000, 48, product at 0x08EA16EC); AddHandler(0x08B87BF0);
own MAC (sceWlanGetEtherAddr); broadcast MAC = FF x6; group "GRPNAME0".
Stop (0x08B87E08): DelHandler, AdhocctlTerm, AdhocTerm.

Control handler 0x08B87BF0 (event, error, arg): events 0..8 through a jump
table at 0x08E5929C (read from the EBOOT):

| event | effect in the game (flags 0x08EDAD50, state 0x08EDAD4C) |
|---|---|
| 0 | error: flag 0x1, state 11, error stored at 0x08EDAD54 |
| 1 | flag 0x2, state 2 |
| 2 | flag 0x4, state 4 -- **connected**: 0x08B88260 reports it as 1 and clears it; Disconnect (0x08B88224) clears it |
| 3 | flag 0x8, state 6 |
| 4 | flag 0x10, state 7 |
| 5 | ignored |
| 6 | flag 0x40, state 8 |
| 7 | flag 0x80, state 9 |
| 8 | flag 0x100, state 10 |

The game's own bits: 0x20 "discover running" (set 0x08B89128, cleared
before Discover stop), 0x200 "abort" (set 0x08B893FC; PTP connect loops stop
on it).

Connecting: not AdhocctlCreate / Join / Scan (not imported) but
**sceNetAdhocDiscover** (5 calls, no pspsdk names): InitStart with a 20-byte
block at 0x08EDAD98 = { 0, "DISCOVER" (8 bytes), 60 (seconds), 0 }, then
GetStatus / Update until done, then Stop / Term (0x08B88448, 0x08B88544,
0x08B890A8, 0x08B8939C). **This is where the Host / Join prompt goes.**
By the game's use: 941B3877 InitStart(block), 944DDBC6 status (polled; 2 =
done, then the game calls A2246614 and reads the result word at
block + 0x20 = 0x08EDADB8, which the game never writes itself: the library
reports it there), 52DE1B97 update(0), F7D13214 stop.

Matching (port 1, one matching object at 0x08EDAD28-0x16A4):
- host: Create(mode 1 HOST, maxpeers from the game, port 1, buf 1024,
  hello 1 s, ping 2 s, initcount 3, msgdelay 0.5 s), Start(evth 54 / 4096,
  inth 54, hello opt 864 bytes); SetHelloOpt(864).
- client: Create(mode 2 CLIENT, maxpeers 4, port 1, ...), Start(no hello).
- SelectTarget (opt 180 or 8 bytes), CancelTargetWithOpt (opt 4),
  SendData (728 bytes from 0x08EDAF34), AbortSendData.
- Events to the game's callback: pspsdk pspAdhocMatchingEvents (HELLO 1,
  JOIN 2, LEFT 3, REJECT 4, CANCEL 5, ACCEPT 6, COMPLETE 7, TIMEOUT 8,
  ERROR 9, DISCONNECT 10, DATA 11, DATA_CONFIRM 12, DATA_TIMEOUT 13).

PTP (reliable streams, port 1, buffer 2792): the host listens
(PtpListen(own MAC, port 1, buf 2792, delay 0.2 s, count 300, queue 1)) and
accepts; clients PtpOpen(own MAC, port 0, host MAC, port 1, ...) and
Connect; Send / Recv non-blocking, Flush, Close; GetPtpStat;
SetSocketAlert(id, 1008). Peers from AdhocctlGetPeerList / GetPeerInfo.
So PSP2i is already a star: every client has one stream to the host.

## Design

**One connection.** Host: listens on TCP (default port 27321, setting).
Joiner: connects to the address typed in the prompt. Every message on it is
a frame: `u32 length, u8 kind, u8 channel, u16 reserved, payload`, where
kind is HELLO (identity: virtual MAC, nickname), PEERS (the host's list),
PTP_OPEN / PTP_DATA / PTP_CLOSE (one channel per PTP socket), MATCH (a
matching message: JOIN / ACCEPT / CANCEL / DATA / LEFT ...), and BYE. The
host forwards frames addressed to another joiner's virtual MAC.

**Room password** (optional, set in the host's prompt). After a joiner's
HELLO the host sends AUTH (the room needs a password, plus a 16-byte random
challenge). The joiner still sees the room in its game's list. When its game
picks the room (sceNetAdhocMatchingSelectTarget), psprecomp holds the JOIN
(psp_adhoc_set_join_gate), the game window shows a password prompt, and the
joiner answers PROOF = SHA-256(challenge, password); the password never goes
over the network. The host answers OK (the JOIN is then sent) or AUTH wrong
with a new challenge (asked again); after 5 wrong answers it drops the
joiner, and a cancelled prompt turns the game's join down (REJECT). Until its
password is right the joiner is in no one's player list and the host passes
it no messages, only the room's HELLOs.

**Identity.** Each player gets a virtual MAC (02:50:32:69:<random 2 bytes>,
locally administered) and the game's nickname; the host hands out the peer
list, which AdhocctlGetPeerList / GetPeerInfo answer from.

**The calls** (psprecomp, our own HLE replacing offline.c's ad hoc table):
- Discover InitStart: ask the host (port/host) for the prompt: Host, or Join +
  address. GetStatus reports running until the connection is up (or failed /
  cancelled), then finished with the result; then the control handler gets
  the "connected" event (from the jump table).
- Matching: the host side runs the game's matching host (hello / join /
  accept / complete) over MATCH frames; events go to the game's callback.
- PTP: sockets map to channels; Listen / Accept / Open / Connect / Send /
  Recv / Flush / Close over PTP_* frames, non-blocking as the game asks.
- Callbacks into the game (the control handler, the matching callback) are
  delivered on the game's own scheduler, as interrupt-style guest calls
  (psp_sched_call_interrupt), written fresh for this.

## Order of work

1. The connection and frames (port/host/adhoc_link.c), the prompt
   (menu: Host / Join + address entry).
2. HLE: Adhocctl + Discover + peer list; the control-handler events.
3. PTP over channels.
4. Matching over MATCH frames.
5. Test: host + 1 joiner over a LAN, then 3 joiners.

## Status (2026-11-02)

Works on one PC: host + 1 joiner over 127.0.0.1 go through Host / Join,
matching, "Begin party play", the party dialog and loading, into the lobby
together. psprecomp src/hle/adhoc.c (the calls), port/host/adhoc_link.c (the
link and the Host / Join window). Settings in psp2i_display.ini:
adhoc_address, adhoc_port (27321), adhoc_name.

The party flow, as PSP2i runs it (each step was a fix):
- MatchingCreate's 9th argument (the callback) is at sp+0 (psp_arg).
- After matching both leave (sceNetAdhocctlDisconnect) and wait for control
  event 2; event 1 is "connected". The link stays up (5 minutes) across this.
- The party's group: the network dialog again, action 4 on the host, 5 on the
  players; same link, ends at once.
- The host's address goes to the players as text (sceNetEtherNtostr/Strton).
- The host is a client of its own party (it connects to its own MAC on
  12000, 12039, 13009): those streams loop back without the link.
- The network module's debug printf (0x08D99A88) is hooked to game_log.txt:
  "[S] sceNetAdhocPtpRecv ...", TPsoComStream commands.

DLC: a host without DLC loads the party with a joiner that has it (tested
with a save that never imported DLC). A save that did import DLC, with the
DLC files then missing from ms0:/PSP/GAME/, stalls on "NOW LOADING": the main
thread waits for a file request (0x08B8C444 / 0x08B8C3B4) that never
completes -- a broken setup, not an ad hoc problem.

Testing on one PC: start FinalBuild and Host; start a second copy with its own
memory stick and no controller, `psp2i.exe --ms GameData\ms2 --no-sdl`
(keyboard), and Join 127.0.0.1. Each copy makes up its own address at start.

Time limits: the link has none on a slow connection (TCP; keep-alive only
for a dead one); matching never reports a timeout from late pings, only a
player whose connection closed. A joiner waits up to 60 s for the host's
answer. The game's own PTP retries (count 300, 0.2 s / 1 s pauses) are the
game's: raise them in its code if far-away players get dropped.

## Next (asked by the user)

- The Host / Join window usable with a controller.
- The game window first in Alt+Tab / the taskbar's order (it comes last),
  at least in FinalBuild -- before the licence checks.

- After ad hoc works: how PSN mode lets players join a session already
  started (not in a quest) -- from the game's code, to bring to ad hoc.
  Research and plan below ("Joining a started session").
- The function that applies other players' movement updates (players
  teleport even on a good connection): find it in the game's code, then
  smooth / interpolate the positions.

## Joining a started session (research 2026-11-02, plan)

Goal: the host's room stays in the room list after "Begin party play", and a
player who arrives later joins it (in the lobby, not in a quest), as PSN
(infrastructure) mode allows.

What the game's code shows so far (addresses: where each source-file /
message string is used):
- One party layer, two back ends. PartyOrgCtrl.cpp (0x08B2A69C, 0x08B2B3D0)
  is the common part; PartyOrgCtrlPSP.cpp (0x08B2C330..0x08B2D42C; its ad hoc
  calls -- leave 0x08B88224, poll 0x08B88260 -- are made from
  0x08B2C898..0x08B2E2E8) is the ad hoc one; TPartyOrgCtrlPSPInfra
  (0x08CA7EA8, "requestNPIDs") is the PSN one, over TPspNpMatching2
  (0x08CB4618, "searchRoomByNpIdCb") -- sceNpMatching2 rooms on Sony's server.
- The session itself is the same in both modes: the host's game runs the
  game room server (GameRoomServer.cpp, 0x08D1F830; Party.cpp 0x08D19ECC..
  0x08D1BDC4) and every player, the host too, talks to it with the same
  command stream (TPsoComStream over TSocketStream: ad hoc PTP, or sceNetInet
  sockets in PSN mode). In ad hoc it listens on PTP ports 12000, 12039,
  13001, 13006, 13009.
- Why the room vanishes in ad hoc: the room list is matching HELLOs. At
  "Begin party play" the host's game stops matching (MatchingStop/Delete,
  then sceNetAdhocctlDisconnect) and moves to the party's group (dialog
  action 4), so it stops announcing. In PSN mode the room lives on the
  matching server, so it stays listed and searchable after the start.
- The host's listeners keep accepting after the start (PtpAccept on
  ports 3..6 is polled the whole session), so at the stream level a late
  player can still connect.

Plan:
1. Confirm the PSN path: in TPartyOrgCtrlPSPInfra / TPspNpMatching2, the
   steps a late player takes (search room -> join room -> get the host's
   address -> connect to the game room server), and whether GameRoomServer
   needs anything different for a member arriving after the start (look for
   a mode / "started" check near 0x08D1F830 and in Party.cpp).
2. Keep the room listed (adhoc.c, no game change): remember the host's last
   matching HELLO data (set_hello) and, while its link is up after the
   game stopped matching, keep sending that HELLO to players on the link.
3. Answer a late JOIN for the host (adhoc.c): the host's game no longer runs
   matching, so our layer replies ACCEPT + COMPLETE itself (only while the
   host's game room server is up -- streams listening on 12000/12039).
4. The late player's game then goes through its own flow unchanged: leave
   matching, dialog action 5 (the link is up: ends at once), connect to the
   host's ports. Test whether GameRoomServer admits it; if it refuses, find
   that check (step 1) and decide between a hook there or driving the PSN
   path's admission.
5. Limits: the party size (matching max 4) -- count the members already in
   before accepting; a quest in progress -- refuse (REJECT) while the host is
   in a quest, if the game's state can be read (to find).

### More from the game's code (2026-11-02)

The game's network mode: a word at 0x08ED59D4 (set 0x08A62D54, read
0x08A62D64): 0 = none (offline), 1 = ad hoc, 2 = PSN (infrastructure).
Helpers: 0x08ACFB4C (an object is online, mode 2), 0x08ACFB84 (the same,
mode 1); 0x08A62D70 returns the stream flag 0x8000 (PSN) / 0x2000 (else)
for the command streams (0x08D988F8). About 60 places read the mode; most
pick the transport (socket type 1 ad hoc / 5 PSN at 0x08D28140, 0x08D2719C,
...), the party back end, or the PSN client object (0x08ED5A18,
0x08A6B194). So the mode cannot simply be set to 2 in ad hoc: the transport
and login would take the PSN paths.

Late join -- the host's server admits a player by MAC: the client login
(PsuClientLogin.cpp, 0x08D14E34..) switches on the mode; in ad hoc (1) the
player's MAC must be in the main server's ad hoc table (count 0x08EE0FF4,
8-byte entries from 0x08EE0FF8, assert "id < g_MainServer_AdhocNum"); in
PSN (2) it goes to 0x08D15004; 0 uses another list (0x08B87B94). That table
is filled when the party forms (from matching), so a late joiner must be
added to it -- find its writer (stores to 0x08EE0FF4 / 0x08EE0FF8), and
compare with what the PSN path (0x08D15004) does for a member arriving
after the start. Plan step 4 above depends on this.

DLC missions that load only in PSN mode: not located yet. Not in the DLC
file loaders (0x08A0AA94 PDR, 0x08A0AB9C DPC: no mode check) nor in the
quest table loader (0x08D25744..). Next: with one mission ID that is
PSN-only (from the user), find its record in the quest tables and the field
compared with the mode; then make that one comparison accept ad hoc (a hook
at the comparison, not the mode word).

### Late join: status (2026-11-02)

Works (host started alone, then a player joined): the host's layer keeps the
room announced after the start, answers the late JOIN as PSP2i's host does
for a first player -- accept ("MLT" + 5 letters/digits), then its party data
(728 bytes: u32 type 0 / 1 "starts", u32 count, 4 x 180-byte entries, the
host first = each player's JOIN data; the host's own entry is in its HELLO
data at +144), paced: accept at once, the party 0.5 s later, "starts" 4 s
later (all at once, the player's game never reached the waiting room and
locked). Made from the host's HELLO when it started alone, else the kept
messages with the party rebuilt (players still on the link + the late one).
The port adds the player's MAC to the host's two party lists (0x08EDAD40 /
0x08EE0FF4, adhoc_late_member) and removes it when it leaves the link. The
late player's game then leaves matching, opens the dialog (action 5) and
logs in to the host's server like a first player.

Still missing (host side): the host's party display does not show the late
player, and there is no "X joined" notice as in PSN mode. The host's party
display is built from the matching members at the start (0x08B89F54 ->
0x08B87F4C); PSN mode adds a member mid-session in TPartyOrgCtrlPSPInfra
(0x08CA7EA8..; its NpMatching2 room event "member joined" -- not located
yet: 0x80111102 at 0x08CA70D8 is an error code, not that event). Next: find
the infra handler that adds a member and shows the notice, and call the same
from ad hoc when a late player logs in.

### Late join: the host's member list (bottom-left bars), findings (2026-11-02)

- The bars read the host client's party table at *0x08ED5A28 (0x09049F10;
  vtable 0x08E391B8; 116-byte records from +44: +2 type 0x12, +4 player
  number 1000 + slot, +8 name UTF-16, +72 level; 0x08A71298(slot) asks it).
- A record is written when the client handles command C:10 S:05 (652 bytes,
  member info; handler 0x08A64764 -> 0x08A6D4FC; client command table at
  0x08E37F2C: pairs S, handler). Found with --watch 0x09049FB4 in a normal
  join.
- The server sends C:0a S:08 / C:10 S:05 / C:10 S:06 about a member to the
  client that logs in (login handler 0x08D15808 -> by mode: ad hoc
  0x08D1612C, PSN 0x08D16510, offline 0x08D16410). In a normal join the
  host's own client logs in after the players, so it gets theirs; joined
  late, only the late player gets them (stream logs) -- the host's client
  never hears of the new member.
- PSN's builder differs from ad hoc's by calling 0x08D182B0 (finds the
  logging-in client's member slot by a 64-byte key, sets its state 5) where
  ad hoc calls 0x08D18ACC directly; no broadcast to the others found yet.
- Done in the port for a late player: the two party MAC lists, the party
  roster (0x08EDAF30..), the server's member slots rebuilt (0x08D15F94).
  Wrong and removed: 0x08B30798 on the bars' table (it fills the party
  controller's own object, vtable 0x08E44920, records from +32).
- Next: make the server send C:10 S:05 (and C:10 S:06, C:0a S:08) about the
  late player to the host's own client -- find the server function that
  sends a member's info to a given client (the builders above, a0 = room
  *0x08EE0FC0, a1 = the client) and call it with the host's client, or
  find PSN's broadcast to existing members.

### Late join: done (2026-11-02)

Host started alone, then a player joins: it gets in, the host's member list
(bottom-left bars) shows it, and the host shows "<name> has Joined" in the
middle of the screen. All in port/host/main.c (game-specific) on top of
adhoc.c's kept room:
- Member list: the host's client learns the party only at its own login
  (C:10 S:05 per member, 0x08D1612C). 20 s and 40 s after a late join the
  port runs that login step again for the host's own client:
  0x08D1612C(room *0x08EE0FC0, client 0x08D1A3F4(room, 0)). Found with
  --watch 0x09049FB4 (the bars' table slot 1) in a normal join.
- Notice: the game's announcement window, as the quest script's
  t.textAnnounce (0x0895B080) uses it: 0x08B92F94(*0x08EDEFA0, UTF-16 text),
  the text "<name> has Joined" with the name from the player's party entry
  (UTF-16 from +16). Shown with the first refresh.
- The leave message (bottom right) is the game's own, already shown.
Not done: room lists (the room terminal); the notice text is fixed English.

## Host plugins (2026-11-27)

- The host sends PLUGINS (frame kind 7) right after a joiner's HELLO: u8 count, then per plugin
  name (32), version (16), SHA-256 of its file (32). Count 0 = no plugins.
- When a joiner's game picks that room (the join gate, before the password if the room has one)
  and the host runs plugins, the joiner sees the list (THE HOST RUNS THESE PLUGINS) with JOIN /
  CANCEL. CANCEL turns the game's join down. No plugins on the host: nothing is shown.
- Joining: only the joiner's plugins whose file has the same SHA-256 as one of the host's stay on;
  the rest pass every call on untouched and get no frame callbacks. All come back on when the
  session ends. The host's own plugins are never switched off.
