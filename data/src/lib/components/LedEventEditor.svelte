<script lang="ts">
	interface Props {
		id: string;
		title: string;
		color: [number, number][];
		time: number;
	}

	let { id, title, color = $bindable(), time = $bindable() }: Props = $props();

	const hex = (entries: [number, number][]) =>
		'#' +
		[0, 1, 2]
			.map((i) => (entries?.[i]?.[1] ?? 0).toString(16).padStart(2, '0'))
			.join('');

	function setChannelColor(next: string) {
		const bytes = [1, 3, 5].map((i) => Number.parseInt(next.slice(i, i + 2), 16));
		if (bytes.some((n) => Number.isNaN(n))) return;
		for (const entry of color) {
			const value = bytes[entry[0]];
			if (value !== undefined) entry[1] = value;
		}
	}
</script>

<div class="grid gap-3 border-t border-line py-4 sm:grid-cols-[minmax(0,1fr)_minmax(110px,150px)_120px] sm:items-start">
	<div class="min-w-0">
		<h3 class="text-[13px] font-semibold">{title}</h3>
		<details class="disclosure border-t-0">
			<summary class="!min-h-0 !py-1.5 text-[11.5px] font-normal text-muted">
				RGB {hex(color)}
			</summary>
			<div class="disclosure-body grid grid-cols-3 gap-2">
				<div class="field">
					<label class="field-label" for="{id}-r">R</label>
					<input id="{id}-r" type="number" min="0" max="255" bind:value={color[0][1]} class="input" />
				</div>
				<div class="field">
					<label class="field-label" for="{id}-g">G</label>
					<input id="{id}-g" type="number" min="0" max="255" bind:value={color[1][1]} class="input" />
				</div>
				<div class="field">
					<label class="field-label" for="{id}-b">B</label>
					<input id="{id}-b" type="number" min="0" max="255" bind:value={color[2][1]} class="input" />
				</div>
			</div>
		</details>
	</div>
	<div class="field">
		<label class="field-label" for="{id}-color">Color</label>
		<input
			id="{id}-color"
			type="color"
			class="color-input"
			value={hex(color)}
			oninput={(e) => setChannelColor(e.currentTarget.value)}
			aria-label="{title} LED color"
		/>
	</div>
	<div class="field">
		<label class="field-label" for="{id}-ms">Duration (ms)</label>
		<input id="{id}-ms" type="number" bind:value={time} placeholder="1000" class="input" />
	</div>
</div>

<style>
	.color-input {
		width: 100%;
		height: 38px;
		padding: 3px;
		border: 1px solid var(--c-line);
		border-radius: 7px;
		background: var(--c-surface);
		cursor: pointer;
	}

	.color-input::-webkit-color-swatch-wrapper {
		padding: 0;
	}

	.color-input::-webkit-color-swatch {
		border: 0;
		border-radius: 4px;
	}

	@media (max-width: 767px) {
		.color-input {
			height: 44px;
		}
	}
</style>
