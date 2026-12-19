# vrboot protocol

The PC app and the Frame panel talk on the local network only, port **47821** (UDP for discovery, TCP for the rest).
The PC app answers only addresses of private networks (10/8, 172.16/12, 192.168/16, link-local, loopback).

## Discovery (UDP)

The Frame sends `vrboot discover 1` (broadcast, and to the last known address of its PC).
Each PC app answers the sender with:

```
vrboot pc 1 <pc_id> <pairing> <name>
```

- `pc_id`: 16 hex digits, random, made once per PC.
- `pairing`: `1` while the PC shows a pairing code, else `0`.
- `name`: the computer's name.

## TCP exchanges

One exchange per connection. Lines of text ending in `\n`, at most 1024 bytes; 10 s timeout. Binary values are hex.
`HMAC` is HMAC-SHA512; `|` is concatenation; `0` is one zero byte.

### Pairing (once)

The user asks the PC app for a code (6 digits, 2 minutes, 5 tries) and types it on the Frame.

```
F: pair 1 <frame_id> <frame_pub> <frame_name>
P: pub <pc_pub>                    (or: err not_pairing)
F: proof <HMAC(shared, "vrboot-pair-frame" 0 code 0 frame_pub pc_pub)>
P: ok <HMAC(shared, "vrboot-pair-pc" 0 code 0 frame_pub pc_pub)>   (or: err bad_code)
```

- `frame_pub`, `pc_pub`: X25519 public keys made for this pairing; `shared` is their X25519 shared secret.
- Both sides then keep `key = first 32 bytes of HMAC(shared, "vrboot-key" 0 code 0 frame_pub pc_pub)`.
- Someone who only listens learns nothing: the code is never sent, and without a private key they can't compute `shared`.

### Commands

```
F: hello 1 <frame_id>
P: nonce <16 random bytes>         (or: err not_paired)
F: do <action> <HMAC(key, "vrboot-cmd" 0 nonce action)>
P: ok <state>                      (or: err <reason>)
```

- `action`: `status`, `start`, `restart` or `stop`.
- `state`: `running`, `stopped`, `starting` or `stopping`.
- The nonce is new for each connection, so a recorded command can't be replayed.

## What the PC app does

- `start`: opens `steam://rungameid/250820` (SteamVR), like double-clicking it in Steam.
- `stop`: asks SteamVR to close (`vrmonitor`), waits up to 10 s, then ends what is left of SteamVR's own programs
  (`vrserver`, `vrmonitor`, `vrcompositor`, `vrdashboard`, `vrwebhelper`, `vrstartup`). Nothing else.
- `restart`: `stop`, then `start`.
