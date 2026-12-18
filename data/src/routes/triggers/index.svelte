<script lang="ts">
	import AppActions from '$lib/components/AppActions.svelte';
	import { route } from 'sv-router/generated';
</script>

<AppActions actions={route.meta.triggersData?.actions} error={route.meta.triggersData?.error} />
