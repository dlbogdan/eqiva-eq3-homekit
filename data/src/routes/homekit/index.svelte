<script lang="ts">
	import AppHomeKit from '$lib/components/AppHomeKit.svelte';
	import { route } from 'sv-router/generated';
</script>

<AppHomeKit
	misc={route.meta.homekitData?.misc}
	hkInfo={route.meta.homekitData?.hkInfo}
	error={route.meta.homekitData?.error}
/>
