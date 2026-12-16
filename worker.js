// Rz Xiter API (Cloudflare Worker + D1). Binding D1 = DB. Secret = ADMIN_TOKEN.

const A = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";

const DUR = { "24h": 24, "7d": 168, "30d": 720 };

const CORS = {

  "Access-Control-Allow-Origin": "*",

  "Access-Control-Allow-Headers": "Content-Type, Authorization",

  "Access-Control-Allow-Methods": "POST, GET, OPTIONS"

};

const json = (o, s = 200) => new Response(JSON.stringify(o), { status: s, headers: { "Content-Type": "application/json", ...CORS } });

const gen = () => { const b = new Uint8Array(6); crypto.getRandomValues(b); let k = "RZ-"; for (const x of b) k += A[x % 32]; return k; };

const out = r => ({

  key: r.code, dur: r.dur, hours: r.hours, createdAt: r.created_at, createdBy: r.created_by,

  activatedAt: r.activated_at, expiresAt: r.expires_at, device: r.device, pausedAt: r.paused_at

});

const getRow = (env, code) => env.DB.prepare("SELECT * FROM rz_keys WHERE code = ?1").bind(code).first();

const RESUME = "UPDATE rz_keys SET expires_at = CASE WHEN activated_at IS NOT NULL THEN expires_at + (?1 - paused_at) ELSE expires_at END, paused_at = NULL WHERE paused_at IS NOT NULL";



async function activate(env, key, device) {

  const code = String(key).trim().toUpperCase();

  const now = Date.now();

  let row = await getRow(env, code);

  if (!row) return { ok: false, error: "CHAVE INVÁLIDA" };

  if (row.paused_at) return { ok: false, error: "CHAVE PAUSADA" };

  if (row.activated_at && now >= row.expires_at) return { ok: false, error: "CHAVE EXPIRADA" };

  if (!row.activated_at)

    await env.DB.prepare("UPDATE rz_keys SET activated_at = ?1, expires_at = ?1 + hours * 3600000, device = ?2 WHERE code = ?3 AND activated_at IS NULL")

      .bind(now, device, code).run();

  else if (!row.device)

    await env.DB.prepare("UPDATE rz_keys SET device = ?1 WHERE code = ?2 AND device IS NULL").bind(device, code).run();

  row = await getRow(env, code);

  if (!row || !row.activated_at) return { ok: false, error: "CHAVE INVÁLIDA" };

  if (row.paused_at) return { ok: false, error: "CHAVE PAUSADA" };

  if (now >= row.expires_at) return { ok: false, error: "CHAVE EXPIRADA" };

  if (row.device !== device) return { ok: false, error: "CHAVE JÁ EM USO EM OUTRO APARELHO" };

  return { ok: true, expiresAt: row.expires_at };

}



export default {

  async fetch(req, env) {

    const u = new URL(req.url);

    if (req.method === "OPTIONS") return new Response(null, { status: 204, headers: CORS });

    if (req.method === "GET" && u.pathname === "/") return new Response("Rz Xiter API online", { headers: CORS });

    if (req.method !== "POST") return json({ ok: false, error: "Método inválido" }, 405);

    let b = {};

    try { b = await req.json(); } catch {}

    try {

      if (u.pathname === "/api/validate") {

        if (typeof b.key !== "string" || typeof b.device !== "string" || b.device.length < 8 || b.device.length > 100)

          return json({ ok: false, error: "Requisição inválida" }, 400);

        return json(await activate(env, b.key, b.device));

      }

      if (u.pathname.startsWith("/admin/")) {

        const tok = env.ADMIN_TOKEN || "";

        if (tok.length < 16 || (req.headers.get("Authorization") || "") !== "Bearer " + tok)

          return json({ ok: false, error: "Não autorizado" }, 401);

        const now = Date.now(), code = String(b.key || "").toUpperCase(), D = env.DB;

        switch (u.pathname) {

          case "/admin/list": {

            const r = await D.prepare("SELECT * FROM rz_keys ORDER BY created_at DESC").all();

            return json({ ok: true, keys: r.results.map(out) });

          }

          case "/admin/create": {

            const n = Math.min(Math.max(parseInt(b.n) || 1, 1), 20);

            if (!DUR[b.dur]) return json({ ok: false, error: "Duração inválida" }, 400);

            const keys = [];

            while (keys.length < n) {

              const c = gen();

              try {

                await D.prepare("INSERT INTO rz_keys (code, dur, hours, created_at, created_by) VALUES (?1, ?2, ?3, ?4, ?5)")

                  .bind(c, b.dur, DUR[b.dur], now, String(b.by || "")).run();

                keys.push(c);

              } catch (e) { if (!String(e).includes("UNIQUE")) throw e; }

            }

            return json({ ok: true, keys });

          }

          case "/admin/delete":

            await D.prepare("DELETE FROM rz_keys WHERE code = ?1").bind(code).run(); return json({ ok: true });

          case "/admin/reset-device":

            await D.prepare("UPDATE rz_keys SET device = NULL WHERE code = ?1").bind(code).run(); return json({ ok: true });

          case "/admin/pause":

            await D.prepare("UPDATE rz_keys SET paused_at = ?1 WHERE code = ?2 AND paused_at IS NULL AND (activated_at IS NULL OR expires_at > ?1)").bind(now, code).run();

            return json({ ok: true });

          case "/admin/resume":

            await D.prepare(RESUME + " AND code = ?2").bind(now, code).run(); return json({ ok: true });

          case "/admin/extend": {

            const h = Math.min(Math.max(parseInt(b.hours) || 0, 1), 720);

            await D.prepare("UPDATE rz_keys SET hours = hours + ?1, expires_at = CASE WHEN activated_at IS NULL THEN expires_at WHEN paused_at IS NULL AND expires_at <= ?3 THEN ?3 + ?1 * 3600000 ELSE expires_at + ?1 * 3600000 END WHERE code = ?2")

              .bind(h, code, now).run();

            return json({ ok: true });

          }

          case "/admin/pause-all": {

            const r = await D.prepare("UPDATE rz_keys SET paused_at = ?1 WHERE paused_at IS NULL AND (activated_at IS NULL OR expires_at > ?1)").bind(now).run();

            return json({ ok: true, changed: r.meta.changes });

          }

          case "/admin/resume-all": {

            const r = await D.prepare(RESUME).bind(now).run(); return json({ ok: true, changed: r.meta.changes });

          }

          case "/admin/reset-all": {

            const r = await D.prepare("UPDATE rz_keys SET device = NULL WHERE device IS NOT NULL").run();

            return json({ ok: true, changed: r.meta.changes });

          }

          case "/admin/purge": {

            const r = await D.prepare("DELETE FROM rz_keys WHERE activated_at IS NOT NULL AND paused_at IS NULL AND expires_at <= ?1").bind(now).run();

            return json({ ok: true, removed: r.meta.changes });

          }

          case "/admin/delete-all": {

            if (b.confirm !== "APAGAR") return json({ ok: false, error: "Confirmação ausente" }, 400);

            const r = await D.prepare("DELETE FROM rz_keys").run(); return json({ ok: true, removed: r.meta.changes });

          }

        }

      }

    } catch (e) { return json({ ok: false, error: "Erro interno" }, 500); }

    return json({ ok: false, error: "Rota não encontrada" }, 404);

  }

};
