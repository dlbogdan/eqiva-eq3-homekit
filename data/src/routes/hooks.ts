import type { Hooks } from 'sv-router';
import type { HKInfo } from '$lib/types/api';
import { fetchJson } from '$lib/services/api';
import { setLoadingState } from '$lib/stores/system.svelte';
import { startSetupHandoff } from '$lib/stores/setupHandoff.svelte';

declare module 'sv-router' {
  interface RouteMeta {
    homeData?: { hkInfo: HKInfo | null; error: string | null };
  }
}

/** The dashboard payload, or the reason it could not be read. */
async function loadHomeData(): Promise<{ hkInfo: HKInfo | null; error: string | null }> {
  try {
    const res = await fetchJson<any>('/config?type=hkinfo');
    if (!res.success) throw new Error(res.error);
    return { hkInfo: res.data as HKInfo, error: null };
  } catch (error) {
    console.error('Failed to load hkinfo:', error);
    return { hkInfo: null, error: error instanceof Error ? error.message : 'Unknown error' };
  }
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
    try {
      homeData = await loadHomeData();
    } finally {
      setLoadingState(false);
    }
    // Overview is always browsable, whether or not a lock is registered. The
    // onboarding hand-over lands directly on `/eqiva` instead of redirecting from
    // here, so a later visit to `/` is never hijacked.
    meta.homeData = homeData;
  },
} satisfies Hooks;
