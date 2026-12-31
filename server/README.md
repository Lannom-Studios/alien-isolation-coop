# The co-op server

Two players meet here by a lobby code. The server gives each of them short-lived access to Cloudflare's relay, which then carries the game between them. It runs on Cloudflare's free plan as one Worker (`src/index.ts`), and the mod uses the one at https://aicoop.lannomstudios.com.

You don't need any of this to play. It's here so that you can see what the server does with your data, and for anyone who wants to run one for themselves and their friends.

## How two players meet

1. The host's game asks for a lobby. It gets a six-character code and credentials for the relay.
2. The friend's game joins with that code and gets credentials of its own.
3. Each game takes an address on the relay and tells the server. The server hands the other player that relay address and a public key. It never hands out anyone's internet address.
4. The two games talk through the relay, encrypted from one game to the other. Neither the server nor the relay can read it. From then on each game asks the server for new credentials every few minutes, and where the other one is when the two lose each other.

## What it keeps

- **Lobbies:** a hash of each player's token, their public key and their address on the relay. A lobby is deleted when the host leaves, or 12 hours after its last use.
- **Reports:** the logs that the telemetry edition of the mod sends. They are deleted 14 days after the developers have fetched them, and after 60 days in any case. The standard edition sends none.
- **Internet addresses:** never stored as they are. To slow down someone who guesses codes or opens lobby after lobby, the server keeps a scrambled form (a hash with a secret in it) for about a day, and for up to 60 days if the connection was blocked. The same scrambled form is the name under which Cloudflare's usage figures count the connection's traffic. The server also counts each address's requests in memory for an hour.

## Limits

Everything runs on the free plan, where going over a limit stops the service instead of billing. The relay is the one part that could bill: it's free up to 1,000 GB a month, and $0.05 per GB after that. Two players move about 0.1 GB an hour, voice included. The `Guard` in `src/index.ts` reads the account's usage every minute while anyone plays, and stops in time:

| Limit | What happens |
|---|---|
| 900 GB in the last 32 days, or 150 GB in a day | No new credentials, and the live ones are taken back |
| 10 GB for one internet connection in a day or two | Its credentials are taken back, and it gets no new ones for two days, or for 30 days if it happens again within a month |
| 1,000 credentials out at once, about one for each player | "The co-op server is full right now" |
| 8 players at once from one internet connection | "Too many players are connected from your internet connection" |
| From one connection: 20 lobbies opened or joined in ten minutes, 200 in a day, or 10 wrong codes in ten minutes | "Too many tries from your connection" |
| No reading of the usage for 15 minutes | No new credentials |
| From one connection in an hour: 2,000 requests, or 100 renewals of credentials | "Too many requests from your connection", or "Too many tries" |
| Reports: 60 and 25 MB a day from one connection, 3,000 a day from everybody, 700 MB in all | The report is refused, and the game tries again later |

Credentials last ten minutes. A running game renews them and keeps its place on the relay.

The free plan has limits of its own for a day: 100,000 requests to the server and 100,000 rows written to its database. A pair that plays for two hours needs about 200 requests and 110 rows, so this is enough for about 500 such pairs a day. Past either limit the server doesn't answer until midnight UTC, and running games lose the relay within ten minutes. The dashboard shows both numbers under **Workers & Pages** and **Durable Objects**.

Cloudflare has no spending limit to set, and its usage figures run a few minutes late. That is why the limits are well below the free amount. If you run your own server, look at the usage now and then.

## Running your own

You need a Cloudflare account, a domain on it, and Node.js.

1. In the dashboard, open **Realtime > TURN Server** and create a key. You get a key ID and an API token.
2. Under **My Profile > API Tokens**, create a custom token with one permission: Account, Account Analytics, Read.
3. In `wrangler.toml`, put your own address in `routes`. (The licence has nothing against that, or against other limits there.)
4. In this folder:

   ```
   npm ci
   npx wrangler login
   npx wrangler deploy
   npx wrangler secret put TURN_KEY_ID
   npx wrangler secret put TURN_KEY_API_TOKEN
   npx wrangler secret put ACCOUNT_ID
   npx wrangler secret put ANALYTICS_TOKEN
   npx wrangler secret put ADMIN_KEY
   ```

   The admin key is any long random text. Only `tools/reports.py` needs it.
5. In the dashboard, under **Workers & Pages > coop-api > Settings > Domains & Routes**, set the route to **Fail closed**.
6. Under your domain's **Security > WAF > Rate limiting rules**, add: URI path starts with `/v1/`, 20 requests in 10 seconds from one address, block for 10 seconds.

Players then put `coop_server = https://your.address` into `coop\coop.ini`. Both need the same one.

`GET /v1/status` says whether the server is open, and why not. `npx wrangler tail` shows its live log.

## Requests

The game sends forms and gets `name=value` lines. A refusal has `error`, and `text`, a sentence for the player.

| Request | From | What |
|---|---|---|
| `GET /v1/status` | anyone | open or closed, the relay's traffic, the players connected |
| `POST /v1/rooms` | the host's game | a new lobby |
| `POST /v1/rooms/<CODE>/join` | the friend's game | the other seat, or this player's own seat again after a crash |
| `POST /v1/rooms/<CODE>/here` | both games | where I am on the relay; where is the other one? Also newer credentials |
| `POST /v1/rooms/<CODE>/leave` | both games | the seat is free; the host leaving closes the lobby |
| `POST /v1/report?session=&part=&build=` | the telemetry edition | a piece of a session's log, zipped |
| `GET /v1/admin/reports`, `GET /v1/admin/reports/<id>`, `POST /v1/admin/fetched` | `tools/reports.py`, with the admin key | the reports |

## Testing

`tests/link` runs this server on your PC, with stand-ins for Cloudflare's own services, a local relay, and pairs of players on a bad network. [Building](../docs/building.md) says how.
