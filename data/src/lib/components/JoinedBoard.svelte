<script lang="ts">
	/**
	 * The page a captive portal hands the phone to, right after the board joined
	 * the home network.
	 *
	 * Why this exists as its own thing: the browser arrived here over the board's
	 * setup access point, and the settings only fully apply after a reboot (the
	 * web server picked its route table for access-point mode and only picks the
	 * normal one at boot). So this component does the reboot, then waits for the
	 * board to answer again and gets out of the way. Doing the reboot on the
	 * portal page instead would cut the access point out from under the
	 * navigation that brought the browser here.
	 */
	type Phase = 'restarting' | 'back' | 'lost' | 'done';
	let phase: Phase = $state('restarting');

	const address = window.location.host;

	const wait = (ms: number) => new Promise<void>((resolve) => setTimeout(resolve, ms));

	async function bringBoardBack() {
		// Deliberately not rebootDevice(): that helper reports a failed request as
		// an error toast, and here a failed request is the expected middle of the
		// sequence, not something to complain about.
		try {
			await fetch('/reboot_device', { method: 'POST' });
		} catch {
			/* the board may already be restarting; the poll below is the judge */
		}
		const deadline = Date.now() + 60000;
		while (Date.now() < deadline) {
			await wait(2000);
			try {
				const response = await fetch('/eqiva/status', { cache: 'no-store' });
				if (response.ok) {
					phase = 'back';
					await wait(4000);
					phase = 'done';
					return;
				}
			} catch {
				/* still booting, or the phone has not roamed over yet */
			}
		}
		phase = 'lost';
	}

	// Only ever run once per page load, and the ?joined=1 marker is dropped
	// straight away so a later reload of this page does not reboot the board
	// again.
	history.replaceState(null, '', '/eqiva');
	void bringBoardBack();
</script>

{#if phase === 'restarting'}
	<div class="card bg-base-100 shadow-sm">
		<div class="card-body flex-row items-center gap-3 p-4">
			<span class="loading loading-ring loading-md text-primary"></span>
			<div>
				<p class="font-medium">Restarting the board on your network</p>
				<p class="text-sm text-base-content/60">
					Keep this page open - it continues on its own once the board answers
					at <span class="font-mono">{address}</span>.
				</p>
			</div>
		</div>
	</div>
{:else if phase === 'back'}
	<div class="alert alert-success">
		<svg xmlns="http://www.w3.org/2000/svg" class="h-6 w-6 shrink-0 stroke-current" fill="none" viewBox="0 0 24 24">
			<path stroke-linecap="round" stroke-linejoin="round" stroke-width="2" d="M9 12l2 2 4-4m6 2a9 9 0 11-18 0 9 9 0 0118 0z" />
		</svg>
		<span>The board is on your network at <span class="font-mono">{address}</span>. Pair your lock below.</span>
	</div>
{:else if phase === 'lost'}
	<div class="alert alert-warning">
		<svg xmlns="http://www.w3.org/2000/svg" class="h-6 w-6 shrink-0 stroke-current" fill="none" viewBox="0 0 24 24">
			<path stroke-linecap="round" stroke-linejoin="round" stroke-width="2" d="M12 9v3.75m0 3.75h.008v.008H12v-.008zM10.29 3.86l-1.94 3.37a2 2 0 01-.34.55l-.24.25a2 2 0 01-.7.44L3.5 9.25a2 2 0 00-1.5 1.94V19a2 2 0 002 2h16a2 2 0 002-2v-7.81a2 2 0 00-1.5-1.94l-3.57-1.03a2 2 0 01-.7-.44l-.24-.25a2 2 0 01-.34-.55L13.71 3.86a2 2 0 00-3.42 0z" />
		</svg>
		<div>
			<span>The board is not answering at <span class="font-mono">{address}</span>.</span>
			<p class="text-sm mt-1">
				Your router may have given it a different address. Check the router's
				client list, or start the board's access point again and reconnect.
			</p>
		</div>
	</div>
{/if}
