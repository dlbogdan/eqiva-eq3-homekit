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
	type Phase = 'restarting' | 'back' | 'lost' | 'done' | 'moving';
	let phase: Phase = $state('restarting');

	const address = window.location.host;

	// The board's address on the home network, handed over by the portal page.
	// It matters because this page was loaded over the setup access point, and the
	// reboot below takes that access point away: the phone goes back to the home
	// network and the address this page came from stops existing. So the poll below
	// tries both addresses and follows whichever one answers.
	const lanHost = (() => {
		const lan = new URLSearchParams(window.location.search).get('lan');
		return lan && lan !== '0.0.0.0' ? lan : null;
	})();

	const wait = (ms: number) => new Promise<void>((resolve) => setTimeout(resolve, ms));

	/**
	 * Is the board answering at `host`?
	 *
	 * `no-cors` on purpose. Reading the body of a response from another origin is
	 * not something this page may do - the board sends no CORS headers - but
	 * reaching it is all that is being asked here: a resolved request means the
	 * address answered, whatever it answered with.
	 */
	async function answersAt(host: string): Promise<boolean> {
		try {
			await fetch(`http://${host}/eqiva/status`, { mode: 'no-cors', cache: 'no-store' });
			return true;
		} catch {
			return false;
		}
	}

	async function bringBoardBack() {
		// Deliberately not rebootDevice(): that helper reports a failed request as
		// an error toast, and here a failed request is the expected middle of the
		// sequence, not something to complain about.
		try {
			await fetch('/reboot_device', { method: 'POST' });
		} catch {
			/* the board may already be restarting; the poll below is the judge */
		}
		const deadline = Date.now() + 90000;
		while (Date.now() < deadline) {
			await wait(2000);
			// First the address this page was loaded from: still the right one while
			// the setup access point is up.
			try {
				const response = await fetch('/eqiva/status', { cache: 'no-store' });
				if (response.ok) {
					phase = 'back';
					await wait(4000);
					phase = 'done';
					return;
				}
			} catch {
				/* still booting, or the access point this page came from is gone */
			}
			// Then the address on the home network. If it answers, the phone has
			// roamed over and the board is reachable there, so move the page to it:
			// every request the pairing page makes afterwards goes to an origin that
			// exists.
			if (lanHost && (await answersAt(lanHost))) {
				phase = 'moving';
				window.location.replace(`http://${lanHost}/eqiva`);
				return;
			}
		}
		phase = 'lost';
	}

	// Only ever run once per page load, and the ?joined=1 marker is dropped
	// straight away so a later reload of this page does not reboot the board
	// again. The ?lan= marker stays: it is what a reload would need to follow the
	// board to the address that works.
	history.replaceState(
		null,
		'',
		lanHost ? `/eqiva?lan=${encodeURIComponent(lanHost)}` : '/eqiva'
	);
	void bringBoardBack();
</script>

{#if phase === 'restarting' || phase === 'moving'}
	<div class="card bg-base-100 shadow-sm">
		<div class="card-body flex-row items-center gap-3 p-4">
			<span class="loading loading-ring loading-md text-primary"></span>
			<div>
				<p class="font-medium">Restarting the board on your network</p>
				<p class="text-sm text-base-content/60">
					Keep this page open - it continues on its own once the board answers
					at <span class="font-mono">{lanHost ?? address}</span>.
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
			<span>The board is not answering at <span class="font-mono">{lanHost ?? address}</span>.</span>
			<p class="text-sm mt-1">
				Your router may have given it a different address. Check the router's
				client list, or open
				<span class="font-mono select-all">http://{lanHost ?? address}/eqiva</span>
				in Safari, or start the board's access point again and reconnect.
			</p>
		</div>
	</div>
{/if}
