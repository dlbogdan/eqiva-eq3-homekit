<script lang="ts">
	/**
	 * The banner the captive portal hands the phone to, at `http://<ap>/eqiva?joined=1`.
	 *
	 * It used to reboot the board here. That was wrong, and it is what broke the
	 * handoff: the reboot takes the setup access point away, and the board does not
	 * forward between its access point interface and its station interface
	 * (`CONFIG_LWIP_IP_FORWARD is not set`), so the access point's address is the only
	 * thing this page - and the pairing UI under it - can talk to. Rebooting here cut
	 * the phone off in the middle of registering the lock.
	 *
	 * So nothing is restarted. The board keeps the access point up until the lock is
	 * registered (see SETUP_AP_HOLD_UNTIL_PAIRED_MS in main/include/SetupAp.hpp), and
	 * this component only watches for the moment that changes: when the address the
	 * page was loaded from stops answering and the board answers at its LAN address
	 * instead, the page follows the board there.
	 */
	type Phase = 'waiting' | 'moving' | 'lost';
	let phase: Phase = $state('waiting');
	let seen = $state(window.location.host);

	const lanHost = (() => {
		const lan = new URLSearchParams(window.location.search).get('lan');
		return lan && lan !== '0.0.0.0' ? lan : null;
	})();

	const wait = (ms: number) => new Promise<void>((resolve) => setTimeout(resolve, ms));

	/**
	 * Does something answer HTTP at `host`?
	 *
	 * `no-cors` on purpose: reading the body of a response from another origin is not
	 * something this page may do - the board sends no CORS headers - but reaching it is
	 * all that is being asked here. A resolved request means it answered, whatever it
	 * answered with.
	 */
	async function answersAt(host: string): Promise<boolean> {
		try {
			await fetch(`http://${host}/eqiva/status`, { mode: 'no-cors', cache: 'no-store' });
			return true;
		} catch {
			return false;
		}
	}

	async function followBoard() {
		if (!lanHost) return;   // nothing to follow: this page is already on the address
		const deadline = Date.now() + 10 * 60000;
		while (Date.now() < deadline) {
			await wait(3000);
			if (await answersAt(lanHost)) {
				// The board answers at home. Move only once this page's own address has
				// gone, otherwise a slow reply here would bounce the phone off a page it
				// is still using.
				if (!(await answersAt(window.location.host))) {
					seen = lanHost;
					phase = 'moving';
					window.location.replace(`http://${lanHost}/eqiva`);
					return;
				}
			}
		}
		phase = 'lost';
	}

	// The ?joined=1 marker is dropped so a later reload of this page does not run the
	// sequence again; ?lan= stays, because a reload would need it to follow the board.
	history.replaceState(
		null,
		'',
		lanHost ? `/eqiva?lan=${encodeURIComponent(lanHost)}` : '/eqiva'
	);
	void followBoard();
</script>

{#if phase === 'waiting'}
	<div class="card bg-base-100 shadow-sm">
		<div class="card-body flex-row items-center gap-3 p-4">
			<span class="loading loading-ring loading-md text-primary"></span>
			<div>
				<p class="font-medium">Registered? Pair the lock below</p>
				<p class="text-sm text-base-content/60">
					The board keeps its access point up while you do that, so this page
					keeps working. When the lock is registered the access point closes and
					this page moves itself to <span class="font-mono">{lanHost ?? 'the board'}</span>.
				</p>
			</div>
		</div>
	</div>
{:else if phase === 'moving'}
	<div class="alert alert-info">
		<svg xmlns="http://www.w3.org/2000/svg" class="h-6 w-6 shrink-0 stroke-current" fill="none" viewBox="0 0 24 24">
			<path stroke-linecap="round" stroke-linejoin="round" stroke-width="2" d="M13 16h-1v-4h-1m0-4h.01M21 12a9 9 0 11-18 0 9 9 0 0118 0z" />
		</svg>
		<span>Moved to the board at <span class="font-mono">{seen}</span>. Keep the page open.</span>
	</div>
{:else if phase === 'lost'}
	<div class="alert alert-warning">
		<svg xmlns="http://www.w3.org/2000/svg" class="h-6 w-6 shrink-0 stroke-current" fill="none" viewBox="0 0 24 24">
			<path stroke-linecap="round" stroke-linejoin="round" stroke-width="2" d="M12 9v3.75m0 3.75h.008v.008H12v-.008zM10.29 3.86l-1.94 3.37a2 2 0 01-.34.55l-.24.25a2 2 0 01-.7.44L3.5 9.25a2 2 0 00-1.5 1.94V19a2 2 0 002 2h16a2 2 0 002-2v-7.81a2 2 0 00-1.5-1.94l-3.57-1.03a2 2 0 01-.7-.44l-.24-.25a2 2 0 01-.34-.55L13.71 3.86a2 2 0 00-3.42 0z" />
		</svg>
		<div>
			<span>The board is not answering at <span class="font-mono">{lanHost ?? seen}</span>.</span>
			<p class="text-sm mt-1">
				Your router may have given it a different address. Open
				<span class="font-mono select-all">http://{lanHost ?? seen}/eqiva</span>
				in Safari, or start the board's access point again and reconnect.
			</p>
		</div>
	</div>
{/if}
