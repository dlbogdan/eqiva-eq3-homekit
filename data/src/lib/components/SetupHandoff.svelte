<script lang="ts">
	import { lockPageUrl } from '$lib/services/setupHandoff';
	import { setupHandoff } from '$lib/stores/setupHandoff.svelte';

	// The app doing the last step of Wi-Fi setup, in the page the person already wants to
	// be in. The copy is one line per state and nothing else: it is read for a few seconds
	// while a board reboots and a phone changes network, and the board explains itself if
	// anything goes wrong. The address stays visible throughout, so there is always
	// something to open by hand if the wait ends badly.
</script>

{#if setupHandoff.phase === 'finishing'}
	<p role="status" class="flex items-center gap-3 text-sm">
		<span class="loading-spinner loading-sm" aria-hidden="true"></span>
		Closing the board&rsquo;s access point&hellip;
	</p>
{:else if setupHandoff.phase === 'waiting'}
	<p role="status" class="flex items-center gap-3 text-sm">
		<span class="loading-spinner loading-sm" aria-hidden="true"></span>
		Restarting on your network&hellip;
	</p>
	<a class="link text-sm font-mono select-all" href={lockPageUrl(setupHandoff.boardUrl)}>
		{setupHandoff.boardUrl}
	</a>
{:else if setupHandoff.phase === 'refused'}
	<p role="alert" class="text-sm">{setupHandoff.message}</p>
	<p class="text-sm text-muted">
		The board kept its access point up &mdash;
		<a class="link" href="/eqiva">set it up here</a>.
	</p>
{:else if setupHandoff.phase === 'gaveUp'}
	<p role="alert" class="text-sm">
		Not answering at <span class="font-mono select-all">{setupHandoff.boardUrl}</span> yet.
	</p>
	<a class="link text-sm" href={lockPageUrl(setupHandoff.boardUrl)}>Open it</a>
{/if}
