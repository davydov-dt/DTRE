// The post to Discord after an upload (when the DISCORD_WEBHOOK secret is
// set): the headline line, the card and the processor, the link. No pings
// (allowed_mentions empty), the player's nick already cleaned (letters,
// digits, spaces, - _), the hardware names in code spans (no markdown, no
// links in them). At most DISCORD_POSTS_PER_MINUTE posts a minute in all.
// A failed post never fails the upload; nothing about the client is logged.

import { translator } from './i18n.js';

const LOOPBACK = ['127.0.0.1', 'localhost', '[::1]'];

// The webhook's address: Discord's over https (or this computer's, for the
// tests' stub); null for anything else.
export function webhookUrl(env) {
    const raw = env.DISCORD_WEBHOOK;
    if (!raw) return null;
    let url;
    try {
        url = new URL(raw);
    } catch {
        return null;
    }
    if (url.protocol === 'https:') return url;
    if (url.protocol === 'http:' && LOOPBACK.includes(url.hostname)) return url;
    return null;
}

// A name in a code span: no backticks, no line breaks, at most 100 characters.
const code = (text) => '`' + String(text).replace(/[`\r\n]/g, '').slice(0, 100) + '`';
const plainNick = (nick) => nick.replace(/_/g, '\\_');

export function discordMessage(page, nick, link) {
    const tr = translator('ru');
    const { t, num } = tr;
    const scene = tr.scene(page.scene);
    const lines = [];
    let head = t(page.kind === 'full' ? 'discordFull' : 'discordNormal', page.version, scene);
    if (nick) head += t('discordBy', plainNick(nick));
    lines.push(head);
    const first = page.segments[0];
    if (page.kind === 'full') {
        lines.push('FPS: ' + page.segments.map((s) => `${tr.part(s.settings)} **${num(s.summary.fps)}**`).join(' · '));
    } else {
        lines.push(t('discordFps', num(first.summary.fps), num(first.summary.low1), num(first.summary.low01)));
    }
    const st = first.settings;
    let where = `${st.width}×${st.height}`;
    if (page.kind !== 'full') {
        where += `, ${tr.part(st)}`;
        // A preset's name is in the part's own ("новый рендер, Высокие").
        if (st.renderer !== 'new' || !['low', 'medium', 'high', 'ultra', 'watt_burning'].includes(st.preset)) where += `, ${tr.preset(st.preset)}`;
    }
    lines.push(`${code(page.computer.gpu)} · ${code(page.computer.cpu)} · ${where}`);
    lines.push(link);
    return {
        content: lines.join('\n').slice(0, 1900),
        allowed_mentions: { parse: [] },
    };
}

export async function postToDiscord(env, id, page, nick, link) {
    const target = webhookUrl(env);
    if (!target) return;
    try {
        const now = Math.floor(Date.now() / 1000);
        const cap = Number(env.DISCORD_POSTS_PER_MINUTE || 6);
        const recent = await env.DB.prepare('SELECT COUNT(*) AS n FROM results WHERE discord_at >= ?').bind(now - 60).first('n');
        if (recent >= cap) return;
        // The slot taken before the post: posts at the same moment count it.
        await env.DB.prepare('UPDATE results SET discord_at = ? WHERE id = ?').bind(now, id).run();
        target.searchParams.set('wait', 'true');
        const answer = await fetch(target.toString(), {
            method: 'POST',
            headers: { 'content-type': 'application/json' },
            body: JSON.stringify(discordMessage(page, nick, link)),
        });
        if (!answer.ok) {
            console.error(`openrts-bench: Discord answered ${answer.status}`);
            return;
        }
        const message = await answer.json().catch(() => null);
        if (message && typeof message.id === 'string' && /^\d{1,24}$/.test(message.id))
            await env.DB.prepare('UPDATE results SET discord_message_id = ? WHERE id = ?').bind(message.id, id).run();
    } catch (error) {
        console.error(`openrts-bench: the Discord post failed (${error?.name || 'error'})`);
    }
}

export async function deleteFromDiscord(env, messageId) {
    const target = webhookUrl(env);
    if (!target || !/^\d{1,24}$/.test(messageId || '')) return;
    try {
        const url = new URL(target.toString());
        url.pathname = `${url.pathname.replace(/\/+$/, '')}/messages/${messageId}`;
        url.searchParams.delete('wait');
        const answer = await fetch(url.toString(), { method: 'DELETE' });
        if (!answer.ok && answer.status !== 404) console.error(`openrts-bench: Discord answered ${answer.status} to the delete`);
    } catch (error) {
        console.error(`openrts-bench: the Discord delete failed (${error?.name || 'error'})`);
    }
}
