import type { Hooks } from 'sv-router';
import type { HKInfo } from '$lib/types/api';
import { setLoadingState } from '$lib/stores/system.svelte';
import { startSetupHandoff } from '$lib/stores/setupHandoff.svelte';
import { navigate } from 'sv-router/generated';

declare module 'sv-router' {
  interface RouteMeta {
    homeData?: { hkInfo: HKInfo | null; error: string | null };
  }
}

/** The dashboard payload, or the reason it could not be read. */
async function loadHomeData(): Promise<{ hkInfo: HKInfo | null; error: string | null }> {
  try {
    const res = await fetch('/config?type=hkinfo').then(r => r.json());
    if (!res.success) throw new Error(res.error);
    return { hkInfo: res.data as HKInfo, error: null };
  } catch (error) {
    console.error('Failed to load hkinfo:', error);
    return { hkInfo: null, error: error instanceof Error ? error.message : 'Unknown error' };
  }
}

/**
 * `true` a lock is registered, `false` the board says nobody is, `null` we could
 * not ask. The three are deliberately distinct: only a definite "nobody" is a
 * reason to move someone somewhere else.
 *
 * Bounded by a timeout because the dashboard must not wait on an endpoint. A
 * board whose EQIVA controller is not running answers slowly or not at all, and
 * that is a reason to show the dashboard, not to hide it.
 */
async function loadRegistered(): Promise<boolean | null> {
  const bounded = new Promise<null>((resolve) => {
    setTimeout(() => resolve(null), 1500);
  });
  const asked = fetch('/eqiva/status')
    .then((r) => (r.ok ? r.json() : null))
    .then((body) => {
      // Older firmware only reports registered. On newer firmware it also
      // includes staged records, which don't count as a completed registration.
      const confirmed = body?.credentialConfirmed ?? body?.registered;
      return typeof confirmed === 'boolean' ? confirmed : null;
    })
    .catch(() => null);
  return Promise.race([bounded, asked]);
}

export default {
  async beforeLoad({ meta, pathname }) {
    // `?continue=1` on any address means: end the setup access point and follow the
    // board onto the home network. It arrives on `/eqiva` rather than `/` because that is
    // the path the access point serves the app on at all (see the captive route table),
    // and it is handled before any page loads its data: on the access point most of the
    // dashboard's endpoints are not served, and the page the person should be looking at
    // is the app with the hand-over running in it - not a second landing page.
    const query = typeof window === 'undefined' ? null : new URLSearchParams(window.location.search);
    if (query?.get('continue') === '1') {
      startSetupHandoff();
      return;
    }
    if (pathname !== '/') {
      return;
    }
    setLoadingState(true);
    let homeData: { hkInfo: HKInfo | null; error: string | null };
    let registered: boolean | null;
    try {
      [homeData, registered] = await Promise.all([loadHomeData(), loadRegistered()]);
    } finally {
      setLoadingState(false);
    }
    meta.homeData = homeData;
    // A board with no lock paired has nothing worth showing on the dashboard: the
    // one useful first action is registering the Key Card, so the address the
    // owner typed lands on the pairing page instead. `navigate(...)` is thrown,
    // not awaited, and outside any catch: sv-router expects a thrown Navigation
    // from a hook, and swallowing it here would render the dashboard underneath a
    // redirect.
    if (registered === false) {
      throw navigate('/eqiva');
    }
  },
} satisfies Hooks;
