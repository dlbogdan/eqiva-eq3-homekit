<script lang="ts">
	let {
		id,
		value = $bindable(),
		placeholder = '',
		disabled = false,
		maxlength,
		autocomplete = 'off'
	}: {
		id: string;
		value: string | undefined;
		placeholder?: string;
		disabled?: boolean;
		maxlength?: number;
		autocomplete?: HTMLInputElement['autocomplete'];
	} = $props();

	let visible = $state(false);
</script>

<div class="relative">
	<input
		{id}
		type={visible ? 'text' : 'password'}
		value={value ?? ''}
		oninput={(e) => (value = e.currentTarget.value)}
		{placeholder}
		{disabled}
		{maxlength}
		{autocomplete}
		autocapitalize="none"
		autocorrect="off"
		spellcheck="false"
		class="input pr-16"
	/>
	<button
		type="button"
		class="btn btn-ghost btn-xs absolute right-1.5 top-1/2 -translate-y-1/2"
		{disabled}
		onclick={() => (visible = !visible)}
		aria-label={visible ? 'Hide password' : 'Show password'}
		aria-pressed={visible}
	>
		{visible ? 'Hide' : 'Show'}
	</button>
</div>
