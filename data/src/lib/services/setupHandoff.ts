/**
 * The last step of Wi-Fi setup, as the app runs it.
 *
 * It used to live on a page of its own between the captive window and the app, and a
 * person standing at the board saw three screens in a row: the save, an "opening main
 * setup" page, and then the app. That middle page was also where a browser-side
 * countdown did its damage - a scripted navigation inside iOS's captive window does
 * not hand off to Safari (measured on the phone, 2026-12-03: the page after the
 * countdown still read `captive.apple.com` / **Captive Wi-Fi**), so the timer produced
 * exactly the dead intermediate page it was meant to avoid. So this runs inside the
 * app, which is already the page the person wants.
 *
 * What it does, in order, and why each step is needed:
 *
 * 1. `POST /setup/finish`, relative, so it reaches the board over the setup access
 *    point - the only path to it while the phone is still associated with it. This is
 *    the event the access point ends on; no clock ends it.
 * 2. The board's reply names its address on the home network. Nothing else can be
 *    trusted for that: the address may have changed since the save, and the page that
 *    opens this one carries no address at all.
 * 3. Poll `GET <boardUrl>setup/ready` until it answers. This is not a decoration: the
 *    phone has to leave the access point and rejoin the home network, and the board has
 *    to come back from its restart with its web server listening. The order and the
 *    duration of those are not knowable in advance (measured: 7-10 s for the roam on
 *    the bench).
 * 4. On the first 204, move to the board's lock page (`/eqiva`). That is the
 *    first thing a person does after Wi-Fi setup, and it is why the dashboard no
 *    longer has to redirect unregistered boards away from `/`.
 *
 * The dependencies are passed in so the sequence can be run against a stubbed fetch on
 * the host: it is the part of the flow where a wrong assumption ends a person's network
 * connection.
 */

export type HandoffPhase = 'idle' | 'finishing' | 'waiting' | 'refused' | 'gaveUp';

export type HandoffOutcome = {
  phase: Exclude<HandoffPhase, 'idle'>;
  /** Where the setup continues, once the board has named it. */
  boardUrl: string;
  /** What the board said, when it refused, or what went wrong. */
  message: string;
  /** Readiness probes made, so a run log can say how long the phone took to roam. */
  polls: number;
};

export type HandoffHooks = {
  fetch: (url: string, init?: RequestInit) => Promise<Response>;
  /** Called once, on the first readiness answer. */
  navigate: (url: string) => void;
  /** Pause between probes; injectable so the host run does not wait in real time. */
  wait: (ms: number) => Promise<void>;
  /** Called after each probe, so the interface can count them. */
  onPolls?: (polls: number) => void;
  /** Called as the sequence moves, so the interface can say what it is waiting for. */
  onPhase?: (phase: Exclude<HandoffPhase, 'idle'>, boardUrl: string) => void;
};

/** How long to keep trying before admitting the phone never left the access point. */
export const READY_POLL_LIMIT = 30;
export const READY_POLL_TIMEOUT_MS = 2500;
export const READY_POLL_INTERVAL_MS = 1000;

/** The page onboarding lands on, once the board answers on the home network. */
export function lockPageUrl(boardUrl: string): string {
  const base = boardUrl.endsWith('/') ? boardUrl : `${boardUrl}/`;
  return `${base}eqiva`;
}

export async function runSetupHandoff(hooks: HandoffHooks): Promise<HandoffOutcome> {
  const outcome: HandoffOutcome = { phase: 'finishing', boardUrl: '', message: '', polls: 0 };

  let boardUrl = '';
  try {
    const response = await hooks.fetch('/setup/finish', { method: 'POST', cache: 'no-store' });
    const body = await response.json().catch(() => ({}));
    if (!response.ok) {
      throw new Error(body?.error ?? 'The board refused to finish the setup.');
    }
    if (!body?.boardUrl) {
      throw new Error('The board did not say where to continue.');
    }
    boardUrl = body.boardUrl;
  } catch (error) {
    outcome.phase = 'refused';
    outcome.message = error instanceof Error ? error.message : 'The board refused to finish the setup.';
    hooks.onPhase?.('refused', '');
    return outcome;
  }

  outcome.boardUrl = boardUrl;
  outcome.phase = 'waiting';
  hooks.onPhase?.('waiting', boardUrl);
  const base = boardUrl.endsWith('/') ? boardUrl : `${boardUrl}/`;
  const readyUrl = `${base}setup/ready`;
  const landingUrl = lockPageUrl(boardUrl);

  for (let attempt = 1; attempt <= READY_POLL_LIMIT; attempt += 1) {
    outcome.polls = attempt;
    hooks.onPolls?.(attempt);
    try {
      const probe = await hooks.fetch(readyUrl, {
        cache: 'no-store',
        credentials: 'omit',
        redirect: 'error',
        signal: AbortSignal.timeout(READY_POLL_TIMEOUT_MS),
      });
      if (probe.status === 204) {
        hooks.navigate(landingUrl);
        return outcome;
      }
    } catch {
      // The board is restarting, or the phone has not left the access point yet: this
      // address is not reachable this second, and the next attempt says so.
    }
    await hooks.wait(READY_POLL_INTERVAL_MS);
  }

  outcome.phase = 'gaveUp';
  hooks.onPhase?.('gaveUp', boardUrl);
  return outcome;
}
