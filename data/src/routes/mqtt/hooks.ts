import type { Hooks } from 'sv-router';
import type { MqttConfig } from '$lib/types/api';
import { fetchJson } from '$lib/services/api';
import { setLoadingState } from '$lib/stores/system.svelte';

declare module 'sv-router' {
  interface RouteMeta {
    mqttData?: { mqtt: MqttConfig | null; error: string | null };
  }
}

export default {
  async beforeLoad({ meta }) {
    try {
      setLoadingState(true);
      const res = await fetchJson<any>('/config?type=mqtt');
      if (!res.success) throw new Error(res.error);
      meta.mqttData = { mqtt: res.data as MqttConfig, error: null };
    } catch (error) {
      console.error('Failed to load mqtt:', error);
      meta.mqttData = { mqtt: null, error: error instanceof Error ? error.message : 'Unknown error' };
    } finally {
      setLoadingState(false);
    }
  },
} satisfies Hooks;
