<script lang="ts">
	import { setupHandoff } from '$lib/stores/setupHandoff.svelte';

	// The app doing the last step of Wi-Fi setup, in the page the person already wants
	// to be in. It ends the board's access point, then follows the board onto the home
	// network; there is no separate "please wait" page in between, because that page was
	// one screen too many and, on a phone, one that could end up stranded inside iOS's
	// captive window.
</script>

{#if setupHandoff.phase === 'finishing'}
	<p role="status" class="text-sm text-base-content/70">Ending the board&rsquo;s setup access point&hellip;</p>
{:else if setupHandoff.phase === 'waiting'}
	<p role="status" class="text-sm text-base-content/70">
		The access point is closed and the board is restarting on your network. Opening
		<span class="font-mono select-all">{setupHandoff.boardUrl}</span> as soon as it
		answers &mdash; your phone has to leave the board&rsquo;s network and come back to
		yours, which takes a few seconds.
	</p>
	<a class="link link-primary" href={setupHandoff.boardUrl}>Open {setupHandoff.boardUrl} now</a>
{:else if setupHandoff.phase === 'refused'}
	<p role="alert" class="text-sm">{setupHandoff.message}</p>
	<p class="text-sm text-base-content/60">
		The board kept its access point up, so everything is still here:
		<a class="link" href="/eqiva">register the lock</a>, or set anything else on this
		page. <a class="link" href="/?continue=1">Try the hand-over again</a>.
	</p>
{:else if setupHandoff.phase === 'gaveUp'}
	<p role="alert" class="text-sm">
		The board is not answering at <span class="font-mono select-all">{setupHandoff.boardUrl}</span>
		yet. Your phone is probably still on the board&rsquo;s network: open this address in
		Safari once it is not.
	</p>
	<a class="link link-primary" href={setupHandoff.boardUrl}>Open {setupHandoff.boardUrl}</a>
{/if}
