# Taking proof photos with your phone

A contestant writing a proof on a PC can photograph the handwritten pages
with their phone without signing in there or browsing the site on it.

## The flow

1. On the proof form (`/problems/:slug`), **Use your phone** opens an upload
   session: `POST /api/v1/photo-handoffs {problem, contest?}` (signed in, proof
   problems only). The response carries the session `id`, a bearer `token`,
   a short `code` and `expires_at`. The token and code are shown only once.
2. The PC shows a QR code for `https://<host>/phone#t=<token>`, plus the short
   address `<host>/phone` and the code (`ABCD-EFGH`) for typing instead.
3. The phone opens `/phone`: a standalone page with no header, links or
   account. It reads the token from the fragment, keeps it in this tab's
   `sessionStorage` and wipes it from the address bar. Without a token it asks
   for the code, which `POST /api/v1/phone-upload/redeem {code}` trades for a
   token of its own.
4. The phone takes photos (`<input capture>` opens the camera) or picks them,
   shrinks them like the PC form does, and uploads them one at a time with a
   progress bar: `POST /api/v1/phone-upload/photos`, the raw image as the body,
   `Authorization: Bearer <token>`.
5. Each stored photo is announced to the owner's open pages: the API publishes
   `{"type":"handoff","action":"photo",...}` on the events channel, and every
   API instance relays it over `/ws/events` like a verdict. The PC fetches the
   image (`GET /api/v1/photo-handoffs/{id}/photos/{n}`) and adds it to the form
   as if it had been picked there. A 5-second poll of
   `GET /api/v1/photo-handoffs/{id}` covers a dropped WebSocket.
6. **Submit proof** sends the photos through the ordinary multipart upload,
   where they are validated again, and revokes the session.

## Security rules

| Rule | How |
|---|---|
| Unguessable | 32 random bytes (base64url) per token; codes are 8 characters of a 31-letter alphabet. Redis stores only SHA-256 hashes of tokens. |
| Short-lived | 15 minutes, fixed at creation; using the link never extends it. Every key carries the same absolute expiry, so nothing outlives the session. |
| Upload only | The token works on `/api/v1/phone-upload*` and nowhere else. It is not a session: account endpoints see an anonymous request. Phone requests send no cookies, and the phone learns only `expires_at`, `photos` and `max_photos`. |
| Single user | A session belongs to the user who opened it. Others get `410` for its status, photos and revocation, the same answer as for an expired link. Opening a new link revokes the user's previous one. |
| Revocable | `DELETE /api/v1/photo-handoffs/{id}` drops the tokens, code and waiting photos at once. The PC page calls it when it closes (`pagehide`, `keepalive`), when the panel is closed, and after the proof is sent. |
| Single-use code | Redeeming a code deletes it (`GETDEL`). Wrong codes count against the caller's address: 10 per 10 minutes. |
| Same limits | 6 photos per session, 10 MB per photo, the same decoding, re-encoding and metadata stripping as PC uploads (`internal/photo`). The count is checked atomically, so parallel uploads cannot exceed it. At most 18 attempts per session count failures too, so bad files cannot be retried endlessly. |
| Rate limited | nginx: 30 requests a minute per address on `/api/v1/phone-upload` (burst 20), 11 MB bodies on that route only. API: 10 new links per user per 10 minutes. |
| Out of logs | The token travels in the URL fragment, which browsers never send to a server or put in a `Referer`. After that it goes only in the `Authorization` header, which neither nginx nor the API logs. `backend/tests/e2e.sh` checks that a token never shows up in the nginx or API logs. |

## Storage

Redis, under `halmos:handoff:`:

| Key | Value |
|---|---|
| `h:{id}` | hash: `user`, `problem`, `contest`, `exp`, `n` (photos), `tries`, `tokens` (hashes), `code`, `m{n}` (photo metadata) |
| `t:{sha256(token)}` | session id |
| `c:{code}` | session id, until redeemed |
| `p:{id}:{n}` | the re-encoded image, a few hundred KB |
| `u:{user}` | the user's live session id |

## Code

- `backend/internal/handoff`: the store and its rules, with tests on an in-memory Redis.
- `backend/internal/api/handoff.go`: the HTTP endpoints and event publishing.
- `frontend/src/handoff.ts`: links, QR drawing (`uqr`) and the phone's API client.
- `frontend/src/components/PhoneHandoff.tsx`: the panel on the proof form.
- `frontend/src/pages/Phone.tsx`: the phone page.

In development the phone must reach the same host as the PC. The QR code uses
the PC page's own origin, so a PC on `localhost` gives a link that only works
on that PC. Open the PC page on the machine's LAN address or the dev domain
instead.
