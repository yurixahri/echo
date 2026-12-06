# Echo Protocol Specification

> Full request/response field definitions, client behavior, and event diagrams
> are maintained in [API_REFERENCE.md](API_REFERENCE.md). This page is a
> protocol overview.

## 1. Network Transport Overview

Communication uses two decoupled protocols:
1. **Control & Chat Protocol (TCP):** ASN.1 DER-encoded messages over TCP (default port `5555`). The client can initiate TLS, and the bundled server pairs with a TLS-terminating proxy (e.g., Nginx `stream` or `frp`) for encrypted deployments.
2. **Voice & Stream Protocol (UDP):** Low-latency binary packets over UDP on the same port (`5555`) with Opus audio and H.264/MPEG-4 video. When SSL is enabled, UDP payloads are encrypted with per-room RFC 8439 ChaCha20-Poly1305 AEAD keys delivered over TCP.

---

## 2. TCP Control Protocol Framing

All TCP packets use a 2-byte big-endian length prefix followed by raw ASN.1 DER data:

```
+-----------------------------+------------------------------------+
| 2-byte Length (Big-Endian)  | ASN.1 DER Encoded Payload (N bytes)|
+-----------------------------+------------------------------------+
```

- **Maximum packet size:** 65,535 bytes.
- Large transfers (files, avatars) are split into chunks.

---

## 3. ASN.1 Protocol Messages (`ProtocolMessage` Choice)

Defined in `ChatProtocol.asn`. Messages are indexed by tag `[0]` through `[44]`:

| Tag | Name | Type | Direction | Description |
|---|---|---|---|---|
| `[0]` | `chat` | `ChatMessage` | Both | Sends or broadcasts a room chat message |
| `[1]` | `system` | `SystemStatus` | Server → Client | Server system telemetry (CPU, uptime) |
| `[2]` | `response` | `Response` | Server → Client | Generic acknowledgement or error for actions |
| `[3]` | `client-check-id` | `ClientCheckID` | Client → Server | Initial handshake: client UUID, name, password |
| `[4]` | `new-user-challenge`| `NewUserChallenge` | Server → Client | Proof-of-Work challenge for new registrations |
| `[5]` | `new-user-proof` | `NewUserProof` | Client → Server | Solution to PoW challenge |
| `[6]` | `claim-admin-privilege` | `ClaimAdminPrivilege` | Client → Server | Submits one-time setup token to claim admin |
| `[7]` | `member_list` | `MemberList` | Server → Client | Returns list of all registered server members |
| `[8]` | `member_detail` | `MemberDetail` | Server → Client | Detailed member card info (join date, roles) |
| `[9]` | `room_list` | `RoomList` | Server → Client | Full list of rooms, occupant users, power levels, and `limit-clients` |
| `[10]` | `create-room` | `CreateRoom` | Client → Server | Request to create a new room with permissions |
| `[11]` | `join-room` | `JoinRoom` | Client → Server | Authenticates & joins chat (0) or voice (1) room |
| `[12]` | `update-server-settings` | `UpdateServerSettings` | Client → Server | Admin updates server display name or password |
| `[13]` | `leave-room` | `LeaveRoom` | Client → Server | Leaves chat (0) or voice (1) room |
| `[14]` | `file-upload-chunk` | `FileUploadChunk` | Client → Server | Uploads a chunk of a chat file attachment |
| `[15]` | `file-download-req` | `FileDownloadReq` | Client → Server | Requests a chunk of an attachment or avatar |
| `[16]` | `file-download-chunk` | `FileDownloadChunk` | Server → Client | Delivers chunk data of requested file |
| `[17]` | `history-req` | `HistoryReq` | Client → Server | Paginates chat history before a given `msg_id` |
| `[18]` | `delete-msg` | `DeleteMsg` | Client → Server | Hard-deletes a message and its disk attachment |
| `[19]` | `get-my-info` | `GetMyInfoReq` | Client → Server | Requests current user profile and server uptime |
| `[20]` | `my-info` | `MyInfo` | Server → Client | Returns user's own UUID, registration, uptime |
| `[21]` | `avatar-upload-chunk`| `AvatarUploadChunk` | Client → Server | Uploads avatar chunk (validated for image magic bytes) |
| `[22]` | `get-roles-req` | `GetRolesReq` | Client → Server | Requests server role definition list |
| `[23]` | `role-list` | `RoleList` | Server → Client | List of roles and permission mappings |
| `[24]` | `create-role` | `CreateRole` | Client → Server | Creates a new role with a name |
| `[25]` | `update-role-perms` | `UpdateRolePerms` | Client → Server | Updates integer/boolean permissions for a role |
| `[26]` | `delete-role` | `DeleteRole` | Client → Server | Deletes a role (cascades user assignments) |
| `[27]` | `get-user-roles-req`| `GetUserRolesReq` | Client → Server | Requests assigned roles for a target user ID |
| `[28]` | `user-roles-list` | `UserRolesList` | Server → Client | List of roles showing checked state for target user |
| `[29]` | `assign-user-roles` | `AssignUserRoles` | Client → Server | Submits comma-separated list of roles for user |
| `[30]` | `kick-user` | `KickUser` | Client → Server | Removes target user from voice (current implementation) |
| `[31]` | `update-room` | `UpdateRoom` | Client → Server | Updates room name, password, power thresholds, and `limit-clients` |
| `[32]` | `poke-user` | `PokeUser` | Client → Server | Sends attention alert toast to target user |
| `[33]` | `get-members-req` | `GetMembersReq` | Client → Server | Requests server member list |
| `[34]` | `get-member-detail-req` | `GetMemberDetailReq` | Client → Server | Requests detail profile card for target user |
| `[35]` | `stream-state-update` | `StreamStateUpdate` | Client → Server | Starts or stops a live stream (source, resolution, FPS, bitrate, title) |
| `[36]` | `stream-watch-req` | `StreamWatchReq` | Client → Server | Subscribes or unsubscribes from a streamer's UDP video/audio feed |
| `[37]` | `get-stream-info-req` | `GetStreamInfoReq` | Client → Server | Requests active stream metadata and viewer count |
| `[38]` | `stream-info` | `StreamInfo` | Server → Client | Returns active stream metadata and viewer count |
| `[39]` | `ban-user` | `BanUser` | Client → Server | Bans a user by ID with optional reason and disconnects them |
| `[40]` | `unban-user` | `UnbanUser` | Client → Server | Removes a user from the server ban list |
| `[41]` | `get-ban-list-req` | `GetBanListReq` | Client → Server | Requests the server ban list |
| `[42]` | `ban-list` | `BanList` | Server → Client | Returns list of banned users, reasons, and timestamps |
| `[43]` | `delete-user` | `DeleteUser` | Client → Server | Admin-only full cascade deletion of a user, messages, roles, bans, and files |
| `[44]` | `udp-session-key` | `UdpSessionKey` | Server → Client | Delivers 32-byte per-room ChaCha20-Poly1305 key (`key`, `room-id`) on voice join & rotation |

---

## 4. Response Events (`ASN1_RESPONE_EVENT`)

Returned inside `response` tag `[2]` with status (`SUCCESS = 200`, `FAILED = 500`, `PASSWORD_REQUIRED = 401`; `ERROR = 400` is also defined):

| Event ID | Enum Name | Description |
|---|---|---|
| 0 | `RESPONSE_USER_CHECK_ID` | Handshake response: returns user ID, avatar, server name, admin status |
| 1 | `RESPONSE_USER_CLAIM_ADMIN_PRIVILEGE` | Result of admin setup key submission |
| 2 | `RESPONSE_CREATE_ROOM` | Result of room creation |
| 3 | `RESPONSE_JOIN_ROOM` | Room authentication response (format: `<room_id>:<type>:<msg>`) |
| 4 | `RESPONSE_UPDATE_SERVER_SETTINGS` | Result of updating server configuration |
| 5 | `RESPONSE_FILE_UPLOAD` | File upload status |
| 6 | `RESPONSE_HISTORY` | End of chat history paging batch |
| 7 | `RESPONSE_DELETE_MSG` | Delete error response; successful deletion is broadcast as `delete-msg` tag `[18]` |
| 8 | `RESPONSE_AVATAR_UPLOAD` | Avatar upload completion status |
| 9 | `RESPONSE_CREATE_ROLE` | Role creation status |
| 10 | `RESPONSE_UPDATE_ROLE_PERMS` | Role permission update status |
| 11 | `RESPONSE_DELETE_ROLE` | Role deletion status |
| 12 | `RESPONSE_ASSIGN_USER_ROLES` | User role assignment status |
| 13 | `RESPONSE_KICK_USER` | Kick execution status |
| 14 | `RESPONSE_UPDATE_ROOM` | Room update status |
| 15 | `RESPONSE_KICKED` | Broadcast to client when kicked from room or server |
| 16 | `RESPONSE_PERMS_UPDATED` | Broadcast when user's permissions or roles change in realtime |
| 17 | `RESPONSE_POKE_USER` | Status of poke delivery |
| 18 | `RESPONSE_POKED` | Incoming poke notification (format: `<sender_name>:<sender_id>:<msg>`) |
| 19 | `RESPONSE_CHAT` | Chat send rejection (e.g., rate limit timeout) |
| 20 | `RESPONSE_BAN_USER` | Result of ban user action |
| 21 | `RESPONSE_UNBAN_USER` | Result of unban user action |
| 22 | `RESPONSE_BANNED` | Notification sent to target user when banned (followed by disconnect) |
| 23 | `RESPONSE_DELETE_USER` | Result of admin delete user action |
| 24 | `RESPONSE_USER_DELETED` | Notification sent to target user when their account is deleted |

---

## 5. Voice UDP Protocol Specification

Voice transmission operates via connectionless UDP datagrams.

### Header Format (29 Bytes Packed)

```cpp
#pragma pack(push, 1)
struct voice_packet_header_t {
    uint32_t magic;        // 0x4543484F ('ECHO')
    uint8_t packet_type;   // 1: PING, 2: DATA, 3: LEAVE, 4: STATE
    uint64_t user_id;      // Sender user ID
    uint64_t room_id;      // Target room ID
    uint32_t seq;          // Packet sequence counter
    uint8_t is_mute;
    uint8_t is_deaf;
    uint16_t payload_size; // Number of bytes following this header
};
#pragma pack(pop)
```

The implementation copies this native packed struct directly without
byte-order conversion; supported Windows and Linux x86-64 builds are little-endian.

### Packet Types

- **`VOICE_PING` (1):** Keep-alive heartbeat sent every 2 seconds (server sweeps peers stale > 15s).
- **`VOICE_DATA` (2):** Audio payload. Header is followed immediately by Opus encoded byte stream.
- **`VOICE_LEAVE` (3):** Sent when leaving channel to immediately flush client from routing table.
- **`VOICE_STATE` (4):** Informs server/peers of mute/deaf state changes.
- **`STREAM_VIDEO_DATA` (10):** Chunked H.264/MPEG-4 live stream video frame relayed to subscribed viewers.
- **`STREAM_KEYFRAME_REQ` (11):** Viewer/server request asking the streamer to emit an immediate IDR keyframe.
- **`STREAM_AUDIO_DATA` (12):** 48kHz stereo Opus stream audio packet relayed to subscribed viewers.

### Per-Room UDP Encryption (ChaCha20-Poly1305 AEAD)

When SSL is enabled on the server connection, UDP packets set the high bit `VOICE_FLAG_ENCRYPTED (0x80)` on `packet_type` (`raw_type = packet_type & 0x7F`):

```
+----------------------------+-------------------+--------------------+--------------------+
| 29-byte Header (AAD)       | 8-byte tx_counter | Encrypted Payload  | 16-byte Poly1305   |
| (packet_type |= 0x80)      | (uint64 LE)       | (ciphertext)       | Auth Tag           |
+----------------------------+-------------------+--------------------+--------------------+
```

- **Key Exchange:** Server sends a 32-byte random per-room key over TLS TCP via `udp-session-key` `[44]` upon voice room join, and rotates + broadcasts a new key whenever a member leaves, is kicked, banned, or disconnects (with a 3-second grace window for in-flight packets).
- **Nonce (12 bytes):** `[sender_user_id (4B LE) | tx_counter (8B LE)]` — unique per sender and packet, avoiding nonce reuse under the shared room key.
- **Zero-Copy Server Relay:** The server verifies the Poly1305 tag once using the room key and forwards the exact encrypted datagram to room peers without re-encrypting.

### Audio Codec Parameters

- **Codec:** Opus
- **Sample Rate:** 48,000 Hz
- **Channels:** 1 (Mono)
- **Sample Format:** 16-bit signed integer PCM
- **Frame Duration:** 10 ms (480 samples per frame)
- **Bitrate:** Configurable 16–128 kbps (default: 40 kbps)
