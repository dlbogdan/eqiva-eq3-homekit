<script lang="ts">
	import AppSystem from '$lib/components/AppSystem.svelte';
	import { route } from 'sv-router/generated';
</script>

<AppSystem misc={route.meta.systemData?.misc} error={route.meta.systemData?.error} />
