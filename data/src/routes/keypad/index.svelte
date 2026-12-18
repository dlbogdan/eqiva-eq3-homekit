<script lang="ts">
	import AppKeypad from '$lib/components/AppKeypad.svelte';
	import { route } from 'sv-router/generated';
</script>

<AppKeypad misc={route.meta.keypadData?.misc} error={route.meta.keypadData?.error} />
