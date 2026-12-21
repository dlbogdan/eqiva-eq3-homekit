<script lang="ts">
	import Icon from './Icon.svelte';
	import UiIcon from './UiIcon.svelte';

	interface Props {
		name: string;
		title: string;
		placeholder: string;
		file: File | null;
		error: string;
		disabled: boolean;
		uploading: boolean;
		idleLabel: string;
		uploadClass: string;
		onFile: (file: File) => boolean;
		onClear: () => void;
		onUpload: () => void;
	}

	let {
		name,
		title,
		placeholder,
		file,
		error,
		disabled,
		uploading,
		idleLabel,
		uploadClass,
		onFile,
		onClear,
		onUpload
	}: Props = $props();

	let inputEl = $state<HTMLInputElement | null>(null);

	$effect(() => {
		if (!file && inputEl) inputEl.value = '';
	});

	function handleChange(event: Event) {
		const input = event.currentTarget as HTMLInputElement;
		const selected = input.files?.[0];
		if (!selected) return;
		if (!onFile(selected)) input.value = '';
	}

	function clear() {
		if (inputEl) inputEl.value = '';
		onClear();
	}

	function formatBytes(bytes: number) {
		if (bytes === 0) return '0 Bytes';
		const sizes = ['Bytes', 'KB', 'MB', 'GB'];
		const i = Math.floor(Math.log(bytes) / Math.log(1024));
		return `${parseFloat((bytes / 1024 ** i).toFixed(2))} ${sizes[i]}`;
	}
</script>

<section class="panel panel-pad space-y-3" aria-labelledby="{name}-heading">
	<h2 id="{name}-heading" class="panel-title">{title}</h2>
	<div
		class="flex min-h-14 items-center gap-2 rounded-[9px] border border-dashed border-line bg-surface2 px-3 py-2.5 focus-within:outline-2 focus-within:outline-offset-2 focus-within:outline-primary"
	>
		<label for="{name}-input" class="flex min-w-0 flex-1 cursor-pointer items-center gap-3">
			<UiIcon name="file-binary" size={22} class="shrink-0 text-primary" />
			<span class="min-w-0 flex-1">
				<span class="block truncate text-sm font-medium">{file ? file.name : placeholder}</span>
				{#if file}<span class="block text-xs text-muted">{formatBytes(file.size)}</span>{/if}
			</span>
		</label>
		<input
			bind:this={inputEl}
			id="{name}-input"
			type="file"
			accept=".bin"
			onchange={handleChange}
			{disabled}
			class="sr-only"
			aria-invalid={error ? 'true' : undefined}
			aria-describedby={error ? `${name}-error` : undefined}
		/>
		{#if file}
			<button
				type="button"
				class="btn btn-ghost btn-sm btn-square shrink-0"
				onclick={clear}
				{disabled}
				aria-label="Clear {title.toLowerCase()} file"
			>
				<Icon name="x" size={16} />
			</button>
		{/if}
	</div>
	{#if error}
		<span id="{name}-error" class="field-help text-bad" role="alert">{error}</span>
	{/if}
	<button type="button" onclick={onUpload} disabled={disabled || !file} class="btn btn-block {uploadClass}">
		{#if uploading}
			<span class="loading-spinner loading-xs"></span>
		{:else}
			<Icon name="upload" size={17} />
		{/if}
		{uploading ? 'Uploading…' : idleLabel}
	</button>
</section>
