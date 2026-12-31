import { DurableObject } from "cloudflare:workers";

// The co-op mod's server (README.md). Two players meet in a room by its short code, and each gets short-lived
// credentials for Cloudflare's TURN relay, which carries the game between them: neither ever learns the other's
// address, only a relay's. Requests are forms and answers are `name=value` lines, so the game needs no JSON parser. An
// answer with `error` also has `text`, a sentence for the player.
//
// The relay is free up to 1,000 GB a month and billed past it, so the Guard hands out credentials only while it can
// read the account's usage and that is well under the limit, and takes back the live ones when it isn't. Anyone can ask
// for some, so it also looks at what each internet line has used.
//
// The Desk keeps the reports that the telemetry edition of the mod sends, until the developers have fetched them.

interface Env {
  ROOMS: DurableObjectNamespace<Room>;
  GUARD: DurableObjectNamespace<Guard>;
  DESK: DurableObjectNamespace<Desk>;
  // Secrets, set with `wrangler secret put`.
  TURN_KEY_ID: string;
  TURN_KEY_API_TOKEN: string;
  ANALYTICS_TOKEN?: string; // an API token with "Account Analytics: Read", to read the relay's usage
  ACCOUNT_ID?: string;
  ADMIN_KEY?: string; // the developers', for /v1/admin
  // Settings (wrangler.toml).
  STOP_GB: string; // no credentials past this much relay traffic in any 32 days
  DAY_GB: string; // nor past this much in a day
  LINE_GB: string; // one internet line past this in a day or two is turned away
  MAX_LIVE: string; // credentials out at once
  // The local test points these at its own stand-ins; unset in production.
  TURN_API?: string;
  GRAPHQL_API?: string;
  TURN_SERVER?: string;
  ROOM_IDLE_MS?: string;
  CHECK_MS?: string;
  RENEW_MS?: string;
  ASKS?: string;
  DAY_ASKS?: string;
  HOUR_ASKS?: string;
  SEATS?: string;
  MAX_REPORTS?: string;
}

const PROTOCOL = "1";
const TURN_API = "https://rtc.live.cloudflare.com";
const GRAPHQL_API = "https://api.cloudflare.com/client/v4/graphql";
const TURN_SERVER = "turn.cloudflare.com:3478";
// Short, since the guard can't take them back once the free plan's requests for the day are used up, and only sees a
// flood when Cloudflare's figures show it: a 1 Gbit/s line moves 75 GB in this time. A game asks for newer ones well
// before the end, and keeps its address on the relay.
const CREDENTIAL_SECONDS = 10 * 60;
const ROOM_IDLE_MS = 12 * 60 * 60 * 1000;
const GONE_MS = 10 * 1000; // a guest who hasn't asked for this long can't be the one the host has lost
const NO_SHOW_MS = 30 * 1000; // nor can one who never got as far as an address on the relay be on their way still
// How often in an hour a seat's address on the relay may change, and the guest be lost: each of them writes a row.
const MOVES = 60;
const GB = 1e9;
const DAY_MS = 24 * 60 * 60 * 1000;
const MAX_FORM = 2048;

// No 0/O, 1/I/L: codes are read out loud and typed.
const CODE_CHARS = "ABCDEFGHJKMNPQRSTUVWXYZ23456789";
const CODE = /^[A-HJKMNP-Z2-9]{6}$/;
const HEX32 = /^[0-9a-f]{32}$/;
const PUBLIC_KEY = /^[0-9a-f]{64}$/;
const BUILD = /^[a-z0-9.]{1,12}$/;
const RELAYED = /^\d{1,3}(\.\d{1,3}){3}:\d{1,5}$/;

type Fields = Record<string, string | number>;

function reply(fields: Fields, status = 200): Response {
  const body = Object.entries(fields)
    .map(([name, value]) => `${name}=${String(value).replace(/[\r\n]+/g, " ")}\n`)
    .join("");
  return new Response(body, {
    status,
    headers: { "Content-Type": "text/plain; charset=utf-8", "Cache-Control": "no-store" },
  });
}

function refuse(error: string, text: string, status = 400, more: Fields = {}): Response {
  return reply({ error, text, ...more }, status);
}

function hex(bytes: Uint8Array): string {
  return Array.from(bytes, (b) => b.toString(16).padStart(2, "0")).join("");
}

function randomHex(bytes: number): string {
  return hex(crypto.getRandomValues(new Uint8Array(bytes)));
}

async function sha256(text: string): Promise<string> {
  return hex(new Uint8Array(await crypto.subtle.digest("SHA-256", new TextEncoder().encode(text))));
}

// The internet line a request comes from: its address, or for IPv6 the /48 that one line can have all of.
function line(request: Request): string {
  const ip = request.headers.get("CF-Connecting-IP") ?? "local";
  if (!ip.includes(":")) return ip;
  const [head = "", tail] = ip.split("::");
  const start = head.split(":").filter(Boolean);
  const end = (tail ?? "").split(":").filter(Boolean);
  const all = [...start, ...Array<string>(Math.max(0, 8 - start.length - end.length)).fill("0"), ...end];
  return all
    .slice(0, 3)
    .map((group) => parseInt(group, 16).toString(16))
    .join(":");
}

// How often something was done in an hour, for each line or seat, counted in memory.
class Hourly {
  private readonly seen = new Map<string, { since: number; times: number }>();

  // Counts one more; whether that is past `most`.
  over(name: string, most: number): boolean {
    const now = Date.now();
    const had = this.seen.get(name);
    if (had && now - had.since < 60 * 60 * 1000) return ++had.times > most;
    if (this.seen.size >= 10000) this.seen.clear();
    this.seen.set(name, { since: now, times: 1 });
    return false;
  }
}

// Requests from one line in an hour (one whose requests land on several copies of the Worker gets more). Past this many
// none reach a Durable Object: those have a number of requests for the day too, and the guard needs some of them to keep
// reading the usage. A game asks about 350 times in its busiest hour, waiting in a lobby.
const HOUR_ASKS = 2000;
const requests = new Hourly();

function newCode(): string {
  let code = "";
  while (code.length < 6) {
    for (const b of crypto.getRandomValues(new Uint8Array(12))) {
      // 248 = 8 x 31: the bytes past it would favour the first letters.
      if (b < 248 && code.length < 6) code += CODE_CHARS[b % CODE_CHARS.length];
    }
  }
  return code;
}

export default {
  async fetch(request: Request, env: Env): Promise<Response> {
    const { pathname } = new URL(request.url);
    const from = line(request);
    if (requests.over(from, Number(env.HOUR_ASKS) || HOUR_ASKS))
      return refuse("slow", "Too many requests from your connection. Wait an hour.", 429);
    const guard = env.GUARD.getByName("guard");
    if (request.method === "GET" && pathname === "/v1/status") return reply(await guard.status());
    if (pathname.startsWith("/v1/admin/")) return admin(request, env, pathname.slice("/v1/admin/".length));
    if (request.method !== "POST")
      return refuse("method", "This is the co-op mod's server; there is nothing to see here.", 405);

    // Stands for the line in everything that is kept. With a secret in it, it can't be turned back into an address.
    const who = (await sha256(`${env.TURN_KEY_API_TOKEN} ${from}`)).slice(0, 16);
    if (pathname === "/v1/report") return report(request, env, who);

    if (!(Number(request.headers.get("Content-Length") ?? NaN) <= MAX_FORM))
      return refuse("form", "That request is too long.", 413); // (before any of it is read)
    const form = new URLSearchParams(await request.text());
    const pub = form.get("pub") ?? "";
    const token = form.get("token") ?? "";
    const build = form.get("build") ?? "";
    if ((form.get("v") ?? "") !== PROTOCOL)
      return refuse("version", "This version of the co-op mod is too old for the co-op server. Update the mod.", 426);

    if (pathname === "/v1/rooms") {
      if (!PUBLIC_KEY.test(pub) || !BUILD.test(build))
        return refuse("form", "The co-op server did not understand the request.");
      const no = await guard.admit(who);
      if (no) return refuse(no.error, no.text, 503);
      for (let tries = 0; tries < 6; tries++) {
        const code = newCode();
        const made = await env.ROOMS.getByName(code).open(code, build, pub);
        if (!made) continue; // that code is in use
        const relay = await guard.issue(made.id, "host", who, false);
        if ("error" in relay) {
          await env.ROOMS.getByName(code).close();
          return refuse(relay.error, relay.text, 503);
        }
        return reply({ code, seat: "host", token: made.token, ...relay });
      }
      return refuse("busy", "The co-op server could not open a lobby. Try again.", 503);
    }

    const match = /^\/v1\/rooms\/([A-Z0-9]{6})\/(join|here|leave)$/.exec(pathname);
    if (!match || !CODE.test(match[1]!)) return refuse("none", "There is no lobby with that code.", 404);
    const code = match[1]!;
    const room = env.ROOMS.getByName(code);

    if (match[2] === "join") {
      if (!PUBLIC_KEY.test(pub) || !BUILD.test(build))
        return refuse("form", "The co-op server did not understand the request.");
      const no = await guard.admit(who);
      if (no) return refuse(no.error, no.text, 503);
      const joined = await room.join(build, pub, HEX32.test(token) ? token : "");
      if (!joined.ok) {
        if (joined.why === "build")
          return refuse(
            "build",
            `The host runs build ${joined.build}, you run ${build}. Both need the same build.`,
            409,
            { build: joined.build },
          );
        if (joined.why === "full") return refuse("full", "That lobby already has two players.", 409);
        await guard.missed(who);
        return refuse("none", "There is no lobby with that code. Check it with your friend.", 404);
      }
      const relay = await guard.issue(joined.id, joined.seat, who, false);
      if ("error" in relay) {
        if (joined.asked) await room.giveBack(joined.token, joined.asked);
        return refuse(relay.error, relay.text, 503);
      }
      return reply({ code, seat: joined.seat, token: joined.token, ...relay });
    }

    if (!HEX32.test(token)) return refuse("token", "You are not in that lobby.", 403);
    if (match[2] === "leave") {
      const left = await room.leave(token, pub);
      if (left) await guard.release(left.id, left.seat);
      return reply({ state: "left" });
    }

    // here: where I am on the relay, and where the other player is.
    const relayed = form.get("relay") ?? "";
    if (relayed && !RELAYED.test(relayed)) return refuse("form", "The co-op server did not understand the request.");
    const here = await room.here(token, relayed, form.get("gone") === "1");
    if (!here.ok) return refuse("closed", "The lobby was closed.", 410);
    let fields: Fields = { state: "ok", peer: here.peer };
    if (here.peer === "here") fields = { ...fields, peer_pub: here.pub, peer_relay: here.relay };
    if (form.get("renew") === "1") {
      const relay = await guard.issue(here.id, here.seat, who, true);
      if ("error" in relay) fields = { ...fields, renew_error: relay.text };
      else fields = { ...fields, ...relay };
    }
    return reply(fields);
  },

  // Keeps the usage figures going when nobody plays, so they cover the last 32 days whatever used the relay, and
  // deletes what is old.
  async scheduled(_event: ScheduledController, env: Env): Promise<void> {
    await Promise.all([env.GUARD.getByName("guard").tidy(), env.DESK.getByName("desk").tidy()]);
  },
} satisfies ExportedHandler<Env>;

// ---- a room: two seats, found by its code ---------------------------------------------------------------------------

interface Seat {
  token: string; // the SHA-256 of the player's token
  pub: string; // the player's public key for this visit; the two derive the link's keys from each other's
  relay: string; // the player's address on the relay, once it has one
}

interface RoomState {
  code: string;
  id: string; // names the room to the guard
  build: string;
  host: Seat;
  guest: Seat | null;
  guestGone: boolean; // the host hasn't heard from the guest for a while: the seat may go to someone else
  // When the guest last asked here: one who is still looking for the host isn't gone. (In storage: as of the last
  // change.)
  guestAsked: number;
  touched: number; // when its end was last put off
}

type SeatName = "host" | "guest";
type Joined =
  | { ok: true; id: string; token: string; seat: SeatName; asked: number }
  | { ok: false; why: "none" | "full" | "build"; build: string };
type Here =
  | { ok: true; id: string; seat: SeatName; peer: "none" | "joining" | "here"; pub: string; relay: string }
  | { ok: false };

export class Room extends DurableObject<Env> {
  private room: RoomState | null = null;
  private readonly moves = new Hourly();

  constructor(ctx: DurableObjectState, env: Env) {
    super(ctx, env);
    void ctx.blockConcurrencyWhile(async () => {
      this.room = (await ctx.storage.get<RoomState>("room")) ?? null;
    });
  }

  private idleMs(): number {
    return Number(this.env.ROOM_IDLE_MS) || ROOM_IDLE_MS;
  }

  // Whether it is time to put off the room's end.
  private due(): boolean {
    return Date.now() - this.room!.touched > this.idleMs() / 8;
  }

  private async save(): Promise<void> {
    const due = this.due();
    if (due) this.room!.touched = Date.now();
    await this.ctx.storage.put("room", this.room);
    if (due) await this.ctx.storage.setAlarm(Date.now() + this.idleMs());
  }

  async open(code: string, build: string, pub: string): Promise<{ id: string; token: string } | null> {
    const token = randomHex(16);
    const hash = await sha256(token);
    if (this.room) return null;
    this.room = {
      code,
      id: randomHex(8),
      build,
      host: { token: hash, pub, relay: "" },
      guest: null,
      guestGone: false,
      guestAsked: 0,
      touched: 0,
    };
    await this.save();
    return { id: this.room.id, token };
  }

  // A player who was here before (a crash, a restart) comes back to their own seat with their token. A new guest's
  // token is the one they sent, if they did: when the answer never reached them, asking again gives them the same seat.
  // (Here and below the room is looked at after the last wait before it changes: two requests that come together take
  // turns.)
  async join(build: string, pub: string, token: string): Promise<Joined> {
    const own = token || randomHex(16);
    const hash = await sha256(own);
    const room = this.room;
    if (!room) return { ok: false, why: "none", build: "" };
    if (room.build !== build) return { ok: false, why: "build", build: room.build };
    if (hash === room.host.token) {
      room.host = { token: hash, pub, relay: "" };
      await this.save();
      return { ok: true, id: room.id, token: own, seat: "host", asked: 0 };
    }
    const back = hash === room.guest?.token;
    if (room.guest && !back && !room.guestGone && !this.noShow()) return { ok: false, why: "full", build: "" };
    room.guest = { token: hash, pub, relay: "" };
    room.guestGone = false;
    const asked = (room.guestAsked = Math.max(Date.now(), room.guestAsked + 1)); // (no two the same)
    await this.save();
    return { ok: true, id: room.id, token: own, seat: "guest", asked: back ? 0 : asked };
  }

  // A new guest who got no way to the relay: the seat is for somebody who can use it. Not when they have asked again
  // since, which may have worked (`asked`: when it was that they took it).
  async giveBack(token: string, asked: number): Promise<void> {
    const hash = await sha256(token);
    const room = this.room;
    if (!room || hash !== room.guest?.token || asked !== room.guestAsked) return;
    room.guest = null;
    await this.save();
  }

  // A guest who took the seat and never got an address on the relay: their game was closed, or the answer was lost.
  private noShow(): boolean {
    return !!this.room?.guest && !this.room.guest.relay && Date.now() - this.room.guestAsked > NO_SHOW_MS;
  }

  // Asked every few seconds until the two are linked, so it writes only what changed.
  async here(token: string, relay: string, gone: boolean): Promise<Here> {
    const hash = await sha256(token);
    const room = this.room;
    const mine = room && (hash === room.host.token ? room.host : hash === room.guest?.token ? room.guest : null);
    if (!room || !mine) return { ok: false };
    const host = mine === room.host;
    let changed = this.due();
    if (relay && relay !== mine.relay && !this.moves.over(host ? "host" : "guest", MOVES)) {
      mine.relay = relay;
      changed = true;
    }
    if (!host) room.guestAsked = Date.now();
    if (!host && room.guestGone) {
      room.guestGone = false;
      changed = true;
    }
    const lost = host && gone && room.guest && !room.guestGone && Date.now() - room.guestAsked > GONE_MS;
    if (lost && !this.moves.over("lost", MOVES)) {
      room.guestGone = true;
      changed = true;
    }
    if (changed) await this.save();
    const seat = host ? "host" : "guest";
    const other = host ? (this.noShow() ? null : room.guest) : room.host;
    if (!other) return { ok: true, id: room.id, seat, peer: "none", pub: "", relay: "" };
    return { ok: true, id: room.id, seat, peer: other.relay ? "here" : "joining", pub: other.pub, relay: other.relay };
  }

  // The host leaving ends the room. `pub` is the key of the visit that ends: a word that got stuck on the way, of a
  // player who has come back since, is too late. (Without one it is whichever visit.)
  async leave(token: string, pub: string): Promise<{ id: string; seat: SeatName } | null> {
    const hash = await sha256(token);
    const room = this.room;
    const mine = room && (hash === room.host.token ? room.host : hash === room.guest?.token ? room.guest : null);
    if (!room || !mine || (pub && pub !== mine.pub)) return null;
    if (mine === room.host) {
      await this.close();
      return { id: room.id, seat: "host" };
    }
    room.guest = null;
    room.guestGone = false;
    await this.save();
    return { id: room.id, seat: "guest" };
  }

  async close(): Promise<void> {
    this.room = null;
    await this.ctx.storage.deleteAlarm();
    await this.ctx.storage.deleteAll();
  }

  override async alarm(): Promise<void> {
    await this.close();
  }
}

// ---- the guard: the relay's credentials, and what they may cost -----------------------------------------------------

type Refusal = { error: string; text: string };
type Credentials = { turn: string; turn_alt: number; user: string; pass: string; ttl: number };

const ASK_MS = 10 * 60 * 1000;
const ASKS = 20; // lobbies opened or joined from one line in ASK_MS
const DAY_ASKS = 200; // and in a day
const MISSES = 10; // wrong codes from one line in ASK_MS
const SEATS = 8; // seats that one line has at once: a full house, but not all of MAX_LIVE
// Credentials of one seat that still work, those to be taken back too. Nobody gets near it while taking them back
// works.
const SEAT_OUT = 12;
const RENEW_MS = 20 * 1000; // from one seat's credentials to its next
const RENEWALS = 100; // for one line in an hour; a game needs 8
const CHECK_MS = 60 * 1000; // how often the usage is read while any credentials are out
const STALE_MS = 15 * 60 * 1000; // usage older than this: no new credentials
const LEDGER_DAYS = 32; // longer than any billing month, so the sum is never less than what the bill counts
const LINES = 500; // read with the usage, the busiest first
// How long a line past LINE_GB is turned away. The first time it is until its traffic is no longer in what is read (the
// other player in its lobby may have sent it all that), and 30 days when it happens again within a month.
const BARRED_DAYS = 2;
const BARRED_AGAIN_DAYS = 30;
const ROUND = 40; // credentials taken back in one go: on the free plan a Worker may send 50 requests at a time
const ROUND_MS = 1000; // until the next go
const ANSWER_MS = 10 * 1000; // how long Cloudflare's services get to answer

interface UsageGroup {
  sum: { egressBytes: number };
  dimensions: { date: string; customIdentifier: string }; // (whichever of the two was asked for)
}

interface Asked extends Record<string, SqlStorageValue> {
  since: number; // when the ten minutes began that `asks` and `misses` are from
  asks: number;
  misses: number;
  day: number; // the day that `today` is from
  today: number;
}

const date = (at: number) => new Date(at).toISOString().slice(0, 10);
const spoken = (at: number) =>
  new Date(at).toLocaleDateString("en-US", { month: "long", day: "numeric", timeZone: "UTC" });

// The free plan also limits the rows that all the objects read and write in a day, to 5 million and 100,000. So what
// every request needs is kept in memory (`out`, `sums`), and the tables have no more indexes than they must.
export class Guard extends DurableObject<Env> {
  private readonly sql: SqlStorage;
  private checking: Promise<void> | null = null;
  private looked = 0; // when the usage was last asked for
  // The seats whose credentials are being made just now: they count as given.
  private coming = new Map<string, { who: string; made: Promise<unknown> }>();
  private readonly renewals = new Hourly();
  private out: number; // the number of rows in `creds`
  private sums = { day: "", month: 0, today: 0, opens: 0 }; // over `days`, as of that day

  constructor(ctx: DurableObjectState, env: Env) {
    super(ctx, env);
    this.sql = ctx.storage.sql;
    this.sql.exec(`
      CREATE TABLE IF NOT EXISTS days (day TEXT PRIMARY KEY, egress INTEGER NOT NULL);
      CREATE TABLE IF NOT EXISTS creds (
        room TEXT NOT NULL,
        seat TEXT NOT NULL,
        username TEXT NOT NULL,
        who TEXT NOT NULL,
        issued INTEGER NOT NULL,
        expires INTEGER NOT NULL,
        ending INTEGER NOT NULL DEFAULT 0, -- 1 + the tries so far, once it is to be taken back
        PRIMARY KEY (room, seat, username)
      ) WITHOUT ROWID;
      CREATE INDEX IF NOT EXISTS creds_who ON creds (who);
      CREATE INDEX IF NOT EXISTS creds_ending ON creds (ending) WHERE ending > 0;
      CREATE TABLE IF NOT EXISTS asked (
        who TEXT PRIMARY KEY,
        since INTEGER NOT NULL,
        asks INTEGER NOT NULL,
        misses INTEGER NOT NULL,
        day INTEGER NOT NULL,
        today INTEGER NOT NULL
      ) WITHOUT ROWID;
      CREATE TABLE IF NOT EXISTS barred (who TEXT PRIMARY KEY, until INTEGER NOT NULL) WITHOUT ROWID;
      CREATE TABLE IF NOT EXISTS facts (name TEXT PRIMARY KEY, value INTEGER NOT NULL);`);
    this.out = this.sql.exec<{ n: number }>("SELECT count(*) AS n FROM creds").one().n;
  }

  private fact(name: string): number {
    return this.sql.exec<{ value: number }>("SELECT value FROM facts WHERE name = ?", name).toArray()[0]?.value ?? 0;
  }

  private setFact(name: string, value: number): void {
    this.sql.exec(
      "INSERT INTO facts (name, value) VALUES (?1, ?2) ON CONFLICT (name) DO UPDATE SET value = ?2 WHERE value <> ?2",
      name,
      value,
    );
  }

  // The account's relay traffic over the last 32 days and today, whatever used it, since the free amount is shared; and
  // the first day on which enough of it is too old to count, when the 32 days are past STOP_GB.
  private traffic(now: number): { month: number; today: number; opens: number } {
    const day = date(now);
    if (this.sums.day === day) return this.sums;
    const days = this.sql
      .exec<{ day: string; egress: number }>(
        "SELECT day, egress FROM days WHERE day >= ? ORDER BY day",
        date(now - (LEDGER_DAYS - 1) * DAY_MS),
      )
      .toArray();
    const month = days.reduce((sum, { egress }) => sum + egress, 0);
    let left = month;
    const last = days.find(({ egress }) => (left -= egress) < Number(this.env.STOP_GB) * GB);
    this.sums = {
      day,
      month,
      today: days.find((d) => d.day === day)?.egress ?? 0,
      opens: Date.parse(last?.day ?? day) + LEDGER_DAYS * DAY_MS,
    };
    return this.sums;
  }

  // Past the month's or the day's traffic. A day's worth is far less than what is left of the month's free amount, so a
  // rush is over before it costs anything.
  private spent(now: number): Refusal | null {
    const { month, today, opens } = this.traffic(now);
    if (!(month < Number(this.env.STOP_GB) * GB))
      return {
        error: "limit",
        text: `The co-op server has used up its free traffic. It opens again on ${spoken(opens)}.`,
      };
    if (!(today < Number(this.env.DAY_GB) * GB))
      return { error: "limit", text: "The co-op server has used up today's traffic. Try again tomorrow." };
    return null;
  }

  private closed(now: number): Refusal | null {
    if (!this.env.ANALYTICS_TOKEN || !this.env.ACCOUNT_ID)
      return { error: "setup", text: "The co-op server is not set up yet." };
    const spent = this.spent(now);
    if (spent) return spent;
    if (now - this.fact("read") > STALE_MS)
      return { error: "stale", text: "The co-op server is having trouble. Try again later." };
    return null;
  }

  // Until when a line is turned away, or was; 0 for most.
  private barredUntil(who: string): number {
    return this.sql.exec<{ until: number }>("SELECT until FROM barred WHERE who = ?", who).toArray()[0]?.until ?? 0;
  }

  // A line that used the relay for something else.
  private barred(who: string, now: number): Refusal | null {
    const until = this.barredUntil(who);
    return until > now
      ? {
          error: "barred",
          text: `Your connection moved far more data than the game does. It is blocked until ${spoken(until)}.`,
        }
      : null;
  }

  private asked(who: string, now: number): Asked {
    const row = this.sql
      .exec<Asked>("SELECT since, asks, misses, day, today FROM asked WHERE who = ?", who)
      .toArray()[0];
    const day = Math.floor(now / DAY_MS);
    const { since, asks, misses } = row && now - row.since < ASK_MS ? row : { since: now, asks: 0, misses: 0 };
    return { since, asks, misses, day, today: row?.day === day ? row.today : 0 };
  }

  private count(who: string, now: number, asks: number, misses: number): void {
    const a = this.asked(who, now);
    this.sql.exec(
      `INSERT INTO asked (who, since, asks, misses, day, today) VALUES (?1, ?2, ?3, ?4, ?5, ?6)
        ON CONFLICT (who) DO UPDATE SET since = ?2, asks = ?3, misses = ?4, day = ?5, today = ?6`,
      who,
      a.since,
      a.asks + asks,
      a.misses + misses,
      a.day,
      a.today + asks,
    );
  }

  // Whether a line may open or join a lobby now; null means yes.
  async admit(who: string): Promise<Refusal | null> {
    const now = Date.now();
    const barred = this.barred(who, now);
    if (barred) return barred;
    const { asks, misses, today } = this.asked(who, now);
    if (asks >= (Number(this.env.ASKS) || ASKS) || misses >= MISSES)
      return { error: "slow", text: "Too many tries from your connection. Wait a few minutes." };
    if (today >= (Number(this.env.DAY_ASKS) || DAY_ASKS))
      return { error: "slow", text: "Too many lobbies from your connection today. Try again tomorrow." };
    this.count(who, now, 1, 0);
    if (now - this.fact("read") > STALE_MS) await this.check();
    return this.closed(Date.now());
  }

  // Whether there is a place for one more player, and for one more from their line.
  private full(who: string, now: number): Refusal | null {
    if (!(this.out + this.coming.size < Number(this.env.MAX_LIVE)))
      return { error: "busy", text: "The co-op server is full right now. Try again later." };
    const seats =
      this.sql
        .exec<{ n: number }>(
          "SELECT count(DISTINCT room || seat) AS n FROM creds WHERE who = ? AND ending = 0 AND expires > ?",
          who,
          now,
        )
        .one().n + [...this.coming.values()].filter((c) => c.who === who).length;
    if (seats >= (Number(this.env.SEATS) || SEATS))
      return { error: "slow", text: "Too many players are connected from your internet connection." };
    return null;
  }

  missed(who: string): void {
    this.count(who, Date.now(), 0, 1);
  }

  // Credentials for one player in a room, from the relay's key, which never leaves here. One at a time for a seat, and
  // it has two at most: a player who comes back has no use for their old ones (but has their place, however full it
  // is), and new ones for a running game replace all but those it is using.
  async issue(room: string, seat: SeatName, who: string, renew: boolean): Promise<Credentials | Refusal> {
    const place = `${room} ${seat}`;
    while (this.coming.has(place)) await this.coming.get(place)!.made;
    const asked = Date.now();
    const had = this.sql
      .exec<{ username: string; issued: number; ending: number }>(
        "SELECT username, issued, ending FROM creds WHERE room = ? AND seat = ? AND expires > ? ORDER BY issued DESC",
        room,
        seat,
        asked,
      )
      .toArray();
    const newest = had.find(({ ending }) => !ending);
    const no = this.barred(who, asked) ?? this.closed(asked) ?? (newest ? null : this.full(who, asked));
    if (no) return no;
    if (had.length >= SEAT_OUT) return { error: "slow", text: "Too many tries. Try again later." };
    if (renew && asked - (newest?.issued ?? 0) < (Number(this.env.RENEW_MS) || RENEW_MS))
      return { error: "slow", text: "The co-op server has just given you a way to the relay. One moment." };
    if (renew && this.renewals.over(who, RENEWALS))
      return { error: "slow", text: "Too many tries from your connection. Wait a few minutes." };
    const made = this.generate(who);
    this.coming.set(place, { who: newest ? "" : who, made });
    const turn = await made;
    this.coming.delete(place);
    if (!turn?.username || !turn.credential)
      return { error: "relay", text: "The co-op server could not reach the relay. Try again." };
    const now = Date.now();
    this.sql.exec(
      "UPDATE creds SET ending = 1 WHERE room = ? AND seat = ? AND ending = 0 AND username <> ?",
      room,
      seat,
      (renew && newest?.username) || "",
    );
    this.sql.exec(
      "INSERT INTO creds (room, seat, username, who, issued, expires) VALUES (?, ?, ?, ?, ?, ?)",
      room,
      seat,
      turn.username,
      who,
      now,
      now + CREDENTIAL_SECONDS * 1000,
    );
    this.out++;
    await this.plan(ROUND_MS);
    // Cloudflare's relay also listens on 443, for a network that blocks 3478.
    return {
      turn: this.env.TURN_SERVER ?? TURN_SERVER,
      turn_alt: this.env.TURN_SERVER ? 0 : 443,
      user: turn.username,
      pass: turn.credential,
      ttl: CREDENTIAL_SECONDS,
    };
  }

  // Asks the relay for credentials, under the line's name in its usage figures; null when it gives none.
  private async generate(who: string): Promise<{ username?: string; credential?: string } | null> {
    try {
      const response = await fetch(
        `${this.env.TURN_API ?? TURN_API}/v1/turn/keys/${this.env.TURN_KEY_ID}/credentials/generate-ice-servers`,
        {
          method: "POST",
          headers: { Authorization: `Bearer ${this.env.TURN_KEY_API_TOKEN}`, "Content-Type": "application/json" },
          body: JSON.stringify({ ttl: CREDENTIAL_SECONDS, customIdentifier: who }),
          signal: AbortSignal.timeout(ANSWER_MS),
        },
      );
      if (!response.ok) {
        console.error(`the relay's credential service answered ${response.status}`);
        return null;
      }
      const body = (await response.json()) as { iceServers?: { username?: string; credential?: string }[] };
      return body.iceServers?.find((server) => server.username && server.credential) ?? null;
    } catch (e) {
      console.error(`the relay's credential service: ${e}`);
      return null;
    }
  }

  // A player left: their credentials end, or the whole room's when the host did.
  async release(room: string, seat: SeatName): Promise<void> {
    this.sql.exec(
      "UPDATE creds SET ending = 1 WHERE room = ?1 AND ending = 0 AND (?2 = 'host' OR seat = ?2)",
      room,
      seat,
    );
    await this.plan(ROUND_MS);
  }

  // Takes back a round of the credentials that are to end, those tried least first; whether all of the round worked.
  private async takeBack(): Promise<boolean> {
    const round = this.sql
      .exec<{ room: string; seat: string; username: string }>(
        "SELECT room, seat, username FROM creds WHERE ending > 0 ORDER BY ending LIMIT ?",
        ROUND,
      )
      .toArray();
    let ok = true;
    const some = async () => {
      for (let row = round.pop(); row; row = round.pop()) {
        const back = await this.revoke(row.username);
        const what = back ? "DELETE FROM creds" : "UPDATE creds SET ending = ending + 1";
        const found = this.sql
          .exec(`${what} WHERE room = ? AND seat = ? AND username = ? RETURNING 1`, row.room, row.seat, row.username)
          .toArray().length; // (none, if it has expired meanwhile)
        if (back) this.out -= found;
        else ok = false;
      }
    };
    await Promise.all(Array.from({ length: 5 }, some));
    return ok;
  }

  private async revoke(username: string): Promise<boolean> {
    try {
      const response = await fetch(
        `${this.env.TURN_API ?? TURN_API}/v1/turn/keys/${this.env.TURN_KEY_ID}/credentials/${encodeURIComponent(username)}/revoke`,
        {
          method: "POST",
          headers: { Authorization: `Bearer ${this.env.TURN_KEY_API_TOKEN}` },
          signal: AbortSignal.timeout(ANSWER_MS),
        },
      );
      if (response.ok || response.status === 404) return true;
      console.error(`revoking credentials: ${response.status}`);
    } catch (e) {
      console.error(`revoking credentials: ${e}`);
    }
    return false;
  }

  private checkMs(): number {
    return Number(this.env.CHECK_MS) || CHECK_MS;
  }

  // The alarm goes off while any credentials are out: after `ms` when some are to be taken back, else when the usage is
  // to be read again.
  private async plan(ms: number): Promise<void> {
    if (this.out === 0) return;
    const ending = this.sql.exec("SELECT 1 FROM creds WHERE ending > 0 LIMIT 1").toArray().length > 0;
    const at = Date.now() + (ending ? ms : this.checkMs());
    const set = await this.ctx.storage.getAlarm();
    if (set === null || set > at) await this.ctx.storage.setAlarm(at);
  }

  // Whatever goes wrong in it, the next one is set: Cloudflare gives up on an alarm that has failed a few times.
  override async alarm(): Promise<void> {
    let ok = false;
    try {
      ok = await this.takeBack();
      if (Date.now() - this.looked >= this.checkMs()) await this.check();
    } finally {
      await this.plan(ok ? ROUND_MS : this.checkMs());
    }
  }

  // Reads the usage and acts on it; calls that come together share one reading.
  check(): Promise<void> {
    this.checking ??= this.readAndAct().finally(async () => {
      this.checking = null;
      await this.plan(ROUND_MS);
    });
    return this.checking;
  }

  private async readAndAct(): Promise<void> {
    this.looked = Date.now();
    this.out -= this.sql.exec("DELETE FROM creds WHERE expires <= ? RETURNING 1", this.looked).toArray().length;
    const lines = await this.readUsage(this.looked);
    const now = Date.now();
    for (const { sum, dimensions } of lines) {
      const who = dimensions.customIdentifier;
      if (!who || !(sum.egressBytes > Number(this.env.LINE_GB) * GB)) continue;
      if (!this.barred(who, now)) {
        const days = this.barredUntil(who) ? BARRED_AGAIN_DAYS : BARRED_DAYS;
        console.warn(
          `line ${who} used ${(sum.egressBytes / GB).toFixed(1)} GB of the relay: turned away for ${days} days`,
        );
        this.sql.exec("INSERT OR REPLACE INTO barred (who, until) VALUES (?, ?)", who, now + days * DAY_MS);
      }
      this.sql.exec("UPDATE creds SET ending = 1 WHERE who = ? AND ending = 0", who);
    }
    if (this.spent(now)) {
      const some = this.sql.exec("SELECT 1 FROM creds WHERE ending = 0 LIMIT 1").toArray().length > 0;
      if (some)
        console.warn(
          "taking back all the credentials:",
          `${(this.traffic(now).month / GB).toFixed(1)} GB used, ${(this.traffic(now).today / GB).toFixed(1)} of them today,`,
          `last read ${Math.round((now - this.fact("read")) / 1000)} s ago`,
        );
      this.sql.exec("UPDATE creds SET ending = 1 WHERE ending = 0");
    }
  }

  // Today's and yesterday's traffic into the ledger; the answer is the lines that used the most in these two days. The
  // first time, and after a day without a reading, it is all the days that the service still has: until they are in it
  // nothing counts as read, and no credentials are given out.
  private async readUsage(now: number): Promise<UsageGroup[]> {
    if (!this.env.ANALYTICS_TOKEN || !this.env.ACCOUNT_ID) return [];
    const day = (back: number) => date(now - back * DAY_MS);
    // To a question that it has heard before, the service may give the answer it gave then, an hour ago or longer. So
    // each one names this moment.
    const until = `${new Date(now).toISOString().slice(0, 19)}Z`;
    const usage = (what: string, from: number, to: number, more: string) =>
      `callsTurnUsageAdaptiveGroups(
        filter: {date_geq: "${day(from)}", date_leq: "${day(to)}", datetime_leq: "${until}"}, ${more}
      ) { dimensions { ${what} } sum { egressBytes } }\n`;
    const keep = (days: UsageGroup[]) => {
      for (const { sum, dimensions } of days) {
        // The figures are sampled and settle later: a day never goes down.
        this.sql.exec(
          `INSERT INTO days (day, egress) VALUES (?1, ?2)
            ON CONFLICT (day) DO UPDATE SET egress = ?2 WHERE egress < ?2`,
          dimensions.date,
          Math.round(sum.egressBytes),
        );
      }
      this.sums.day = ""; // (to be added up again)
    };
    const { account: recent } = await this.ask(
      "days: " +
        usage("date", 1, 0, "limit: 2") +
        "lines: " +
        usage("customIdentifier", 1, 0, `limit: ${LINES}, orderBy: [sum_egressBytes_DESC]`),
    );
    if (!recent) return [];
    keep(recent["days"] ?? []);
    const lines = recent["lines"] ?? [];
    this.setFact("lines", lines.length);
    if (now - this.fact("read") > DAY_MS) {
      let from = 2;
      for (let days = 6; from < LEDGER_DAYS;) {
        const to = Math.min(from + days - 1, LEDGER_DAYS - 1);
        let nodes = "";
        for (let back = from; back <= to; back++) nodes += `d${back}: ` + usage("date", back, back, "limit: 1");
        const { account: older, error } = await this.ask(nodes);
        if (older) {
          keep(Object.values(older).flat());
          from = to + 1;
        } else if (!/older than/i.test(error))
          return lines; // something is wrong: all of it again at the next reading
        else if (days > 1)
          days = 1; // some of these days are further back than the service keeps: one by one, then
        else break;
      }
      if (from < LEDGER_DAYS) console.log(`the relay's usage goes back ${from} days`);
    }
    this.sql.exec("DELETE FROM days WHERE day < ?", day(LEDGER_DAYS + 1));
    this.setFact("read", now);
    return lines;
  }

  private async ask(nodes: string): Promise<{ account: Record<string, UsageGroup[]> | null; error: string }> {
    try {
      const response = await fetch(this.env.GRAPHQL_API ?? GRAPHQL_API, {
        method: "POST",
        headers: { Authorization: `Bearer ${this.env.ANALYTICS_TOKEN}`, "Content-Type": "application/json" },
        body: JSON.stringify({
          query: `{ viewer { accounts(filter: {accountTag: "${this.env.ACCOUNT_ID}"}) { ${nodes} } } }`,
        }),
        signal: AbortSignal.timeout(ANSWER_MS),
      });
      const body = (await response.json()) as {
        data?: { viewer?: { accounts?: Record<string, UsageGroup[]>[] } } | null;
        errors?: { message: string }[] | null;
      };
      const account = body.data?.viewer?.accounts?.[0];
      if (response.ok && !body.errors?.length && account) return { account, error: "" };
      const error = body.errors?.map((e) => e.message).join("; ") || "no account in the answer";
      console.error(`reading the relay's usage: ${response.status} ${error}`);
      return { account: null, error };
    } catch (e) {
      console.error(`reading the relay's usage: ${e}`);
      return { account: null, error: "" };
    }
  }

  // Twice an hour, whether anybody plays or not.
  async tidy(): Promise<void> {
    const now = Date.now();
    this.sql.exec("DELETE FROM asked WHERE since <= ?", now - DAY_MS);
    this.sql.exec("DELETE FROM barred WHERE until <= ?", now - 30 * DAY_MS);
    await this.check();
  }

  // `lines`: how many the usage figures tell apart.
  status(): Fields {
    const now = Date.now();
    const no = this.closed(now);
    const { month, today } = this.traffic(now);
    return {
      state: no ? "closed" : "open",
      ...(no ? { reason: no.error } : {}),
      used_gb: (month / GB).toFixed(2),
      stop_gb: this.env.STOP_GB,
      today_gb: (today / GB).toFixed(2),
      day_gb: this.env.DAY_GB,
      live: this.out,
      lines: this.fact("lines"),
    };
  }
}

// ---- the desk: reports from the telemetry edition -------------------------------------------------------------------

const MAX_REPORT = 1_900_000; // zipped; a row holds 2 MB
const LINE_REPORTS = 60; // from one line in a day
const LINE_BYTES = 25_000_000;
const DAY_REPORTS = 3000; // from everybody in a day: each writes a few of the free plan's rows
const MAX_REPORTS = 20_000; // here at once
const MAX_BYTES = 700_000_000; // the free plan's limit for one object is 1 GB
const KEEP_FETCHED_MS = 14 * DAY_MS;
const KEEP_MS = 60 * DAY_MS;

interface ReportRow extends Record<string, SqlStorageValue> {
  id: number;
  session: string;
  part: number;
  build: number;
  at: number;
  bytes: number;
}

function json(value: unknown, status = 200): Response {
  return Response.json(value, { status, headers: { "Cache-Control": "no-store" } });
}

// One part of a session's log, zipped. The session's name is a random number the game made up for it.
async function report(request: Request, env: Env, who: string): Promise<Response> {
  const about = new URL(request.url).searchParams;
  const session = about.get("session") ?? "";
  const part = Number(about.get("part"));
  const build = Number(about.get("build"));
  if (
    !/^[0-9a-f]{8}$/.test(session) ||
    !Number.isInteger(part) ||
    part < 1 ||
    part > 1000 ||
    !Number.isInteger(build) ||
    build < 1 ||
    build > 100000
  )
    return refuse("form", "That is no report.");
  if (!(Number(request.headers.get("Content-Length") ?? NaN) <= MAX_REPORT))
    return refuse("form", "That report is too long.", 413); // (before any of it is read)
  const body = await request.arrayBuffer();
  const head = new Uint8Array(body, 0, Math.min(2, body.byteLength));
  if (body.byteLength > MAX_REPORT || head[0] !== 0x1f || head[1] !== 0x8b)
    return refuse("form", "A report is sent as gzip.");
  const kept = await env.DESK.getByName("desk").keep(who, session, part, build, body);
  if (kept === "slow") return refuse("slow", "Enough reports from your connection for today.", 429);
  if (kept === "full") return refuse("full", "There is no room for more reports right now.", 503);
  return reply({ state: "ok" });
}

async function admin(request: Request, env: Env, what: string): Promise<Response> {
  // Hashes of the same length, so the comparison takes the same time whatever is sent.
  const [given, want] = await Promise.all([
    sha256(request.headers.get("X-Coop-Admin") ?? ""),
    sha256(env.ADMIN_KEY ?? ""),
  ]);
  const same = crypto.subtle.timingSafeEqual(new TextEncoder().encode(given), new TextEncoder().encode(want));
  if (!env.ADMIN_KEY || env.ADMIN_KEY.length < 32 || !same) return json({ error: "not allowed" }, 403);
  const desk = env.DESK.getByName("desk");
  if (request.method === "GET" && what === "reports") return json(await desk.reports());
  if (request.method === "POST" && what === "fetched")
    return json(await desk.fetched((await request.json()) as number[]));
  const id = request.method === "GET" ? /^reports\/(\d+)$/.exec(what)?.[1] : undefined;
  if (!id) return json({ error: "no such request" }, 404);
  const body = await desk.report(Number(id));
  return body
    ? new Response(body, { headers: { "Content-Type": "application/gzip", "Cache-Control": "no-store" } })
    : json({ error: "no such report" }, 404);
}

export class Desk extends DurableObject<Env> {
  private readonly sql: SqlStorage;

  constructor(ctx: DurableObjectState, env: Env) {
    super(ctx, env);
    this.sql = ctx.storage.sql;
    // `sent`: what each line sent today. `totals`: counted along, since adding the reports up for each new one would
    // use up what the free plan lets an object read in a day.
    this.sql.exec(`
      CREATE TABLE IF NOT EXISTS reports (
        id INTEGER PRIMARY KEY AUTOINCREMENT,
        session TEXT NOT NULL,
        part INTEGER NOT NULL,
        build INTEGER NOT NULL,
        at INTEGER NOT NULL,
        fetched INTEGER NOT NULL DEFAULT 0, -- when, once the developers have it
        body BLOB NOT NULL,
        UNIQUE (session, part)
      );
      CREATE INDEX IF NOT EXISTS reports_fetched ON reports (fetched);
      CREATE TABLE IF NOT EXISTS sent (
        who TEXT PRIMARY KEY,
        since INTEGER NOT NULL,
        reports INTEGER NOT NULL,
        bytes INTEGER NOT NULL
      ) WITHOUT ROWID;
      CREATE TABLE IF NOT EXISTS totals (
        one INTEGER PRIMARY KEY,
        reports INTEGER NOT NULL,
        bytes INTEGER NOT NULL,
        day INTEGER NOT NULL,
        today INTEGER NOT NULL
      );
      INSERT OR IGNORE INTO totals VALUES (1, 0, 0, 0, 0);`);
  }

  // Deletes reports; how many.
  private remove(which: string, ...values: SqlStorageValue[]): number {
    const gone = this.sql
      .exec<{ bytes: number }>(`DELETE FROM reports WHERE ${which} RETURNING length(body) AS bytes`, ...values)
      .toArray();
    if (gone.length)
      this.sql.exec(
        "UPDATE totals SET reports = reports - ?, bytes = bytes - ?",
        gone.length,
        gone.reduce((sum, { bytes }) => sum + bytes, 0),
      );
    return gone.length;
  }

  // "ok" also for one that is here already; "slow" when its line has sent enough for today, "full" when there is no
  // room.
  keep(who: string, session: string, part: number, build: number, body: ArrayBuffer): "ok" | "slow" | "full" {
    const now = Date.now();
    const day = Math.floor(now / DAY_MS);
    const row = this.sql
      .exec<{ since: number; reports: number; bytes: number }>(
        "SELECT since, reports, bytes FROM sent WHERE who = ?",
        who,
      )
      .toArray()[0];
    const sent = row && now - row.since < DAY_MS ? row : { since: now, reports: 0, bytes: 0 };
    if (sent.reports >= LINE_REPORTS || sent.bytes + body.byteLength > LINE_BYTES) return "slow";
    if (this.sql.exec("SELECT 1 FROM reports WHERE session = ? AND part = ?", session, part).toArray().length)
      return "ok";
    const totals = () =>
      this.sql
        .exec<{ reports: number; bytes: number; day: number; today: number }>(
          "SELECT reports, bytes, day, today FROM totals",
        )
        .one();
    const today = totals().day === day ? totals().today : 0;
    if (today >= DAY_REPORTS) return "full";
    // Those that the developers have make room. The others stay, so that nobody can push them out by sending more.
    while (
      totals().reports >= (Number(this.env.MAX_REPORTS) || MAX_REPORTS) ||
      totals().bytes + body.byteLength > MAX_BYTES
    ) {
      if (!this.remove("id = (SELECT id FROM reports WHERE fetched > 0 ORDER BY fetched LIMIT 1)")) return "full";
    }
    this.sql.exec(
      "INSERT INTO reports (session, part, build, at, body) VALUES (?, ?, ?, ?, ?)",
      session,
      part,
      build,
      now,
      body,
    );
    this.sql.exec(
      `INSERT INTO sent (who, since, reports, bytes) VALUES (?1, ?2, ?3, ?4)
        ON CONFLICT (who) DO UPDATE SET since = ?2, reports = ?3, bytes = ?4`,
      who,
      sent.since,
      sent.reports + 1,
      sent.bytes + body.byteLength,
    );
    this.sql.exec(
      "UPDATE totals SET reports = reports + 1, bytes = bytes + ?, day = ?, today = ?",
      body.byteLength,
      day,
      today + 1,
    );
    return "ok";
  }

  reports(): ReportRow[] {
    return this.sql
      .exec<ReportRow>(
        `SELECT id, session, part, build, at, length(body) AS bytes FROM reports
          WHERE fetched = 0 ORDER BY id LIMIT 500`,
      )
      .toArray();
  }

  report(id: number): ArrayBuffer | null {
    return this.sql.exec<{ body: ArrayBuffer }>("SELECT body FROM reports WHERE id = ?", id).toArray()[0]?.body ?? null;
  }

  fetched(ids: number[]): { fetched: number } {
    for (const id of ids) this.sql.exec("UPDATE reports SET fetched = ? WHERE id = ? AND fetched = 0", Date.now(), id);
    return { fetched: ids.length };
  }

  // Twice an hour.
  tidy(): void {
    const now = Date.now();
    this.sql.exec("DELETE FROM sent WHERE since <= ?", now - DAY_MS);
    this.remove("fetched > 0 AND fetched < ?", now - KEEP_FETCHED_MS);
    // The oldest has the lowest number.
    while (this.remove("id = (SELECT min(id) FROM reports) AND at < ?", now - KEEP_MS));
  }
}
