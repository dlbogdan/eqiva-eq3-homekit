<script lang="ts">
	import { onMount, onDestroy, untrack } from 'svelte';
	import { fade } from 'svelte/transition';
	import type { LogLevel } from '$lib/types/api';
	import ws from '$lib/services/ws.js';
	import { systemInfo } from '$lib/stores/system.svelte';
	import { clearLogs, logs } from '$lib/stores/logs.svelte';
	import { createVirtualizer } from '@tanstack/svelte-virtual';
	import Icon from './Icon.svelte';

	let scrollEl = $state<HTMLDivElement | null>(null);
	let virtualizer = $state<ReturnType<typeof createVirtualizer<HTMLDivElement, Element>> | null>(null);

	let autoScrollActive = $state(true);
	let toolbarExpanded = $state(false);
	let previousLogCount = $state(0);
	let isProgrammaticScroll = false;
	let lastScrollTop = 0;
	let isInitialized = false;

	let atBottom = $derived(() => {
		if (!virtualizer) return true;
		const lastItem = $virtualizer?.getVirtualItems().at(-1);
		if (!lastItem) return true;
		return lastItem.index >= filteredCount() - 1;
	});

	let searchText = $state('');
	let logLevels = $state<Record<LogLevel, boolean>>({
		ERROR: true,
		WARN: true,
		INFO: true,
		DEBUG: true,
		VERBOSE: true
	});

	let currentTime = $state(new Date());
	let timeUpdateInterval = $state<ReturnType<typeof setInterval>>();

	const sysLogLevel = $derived(String(systemInfo.log_level));
	const backLogMaxSize = $derived(String(systemInfo.backlog_max_size));
	let debounceTimer: ReturnType<typeof setTimeout>;

	function getLogLevelColor(level: LogLevel): string {
		return `level-${level}`;
	}

	function getLogLevelBadgeStyle(level: LogLevel, active: boolean): string {
		if (!active) return 'bg-base-300/50 text-muted';
		return `badge-level-${level}`;
	}

	function formatRelativeTime(ts: string | number | Date) {
		const then = new Date(ts);
		const diffInSeconds = Math.floor((currentTime.getTime() - then.getTime()) / 1000);
		if (diffInSeconds < 5) return 'just now';
		if (diffInSeconds < 60) return `${diffInSeconds}s ago`;
		if (diffInSeconds < 3600) return `${Math.floor(diffInSeconds / 60)}m ago`;
		if (diffInSeconds < 86400) return `${Math.floor(diffInSeconds / 3600)}h ago`;
		return then.toLocaleDateString();
	}

	function toggleLogLevel(level: LogLevel): void {
		logLevels[level] = !logLevels[level];
		localStorage.setItem('logviewer-levels', JSON.stringify(logLevels));
	}

	let filteredLogs = $derived(() =>
		logs.filter((log) => {
			const logLevel = log.level ? log.level.toUpperCase() : 'UNKNOWN';
			const levelMatch = logLevel in logLevels && logLevels[logLevel as LogLevel];
			const searchMatch =
				!searchText ||
				log.msg.toLowerCase().includes(searchText.toLowerCase()) ||
				(log.tag && log.tag.toLowerCase().includes(searchText.toLowerCase()));
			return levelMatch && searchMatch;
		})
	);

	let filteredCount = $derived(() => filteredLogs().length);

	const virtualizerOptions = {
		getScrollElement: () => scrollEl,
		estimateSize: () => 46
	};

	function doScroll(index: number, behavior: ScrollBehavior = 'smooth') {
		isProgrammaticScroll = true;
		$virtualizer?.scrollToIndex(index, { align: 'end', behavior });
		setTimeout(() => {
			isProgrammaticScroll = false;
		}, 100);
	}

	function onScroll(e: Event) {
		if (isProgrammaticScroll) {
			lastScrollTop = (e.target as HTMLDivElement).scrollTop;
			return;
		}
		const scrollTop = (e.target as HTMLDivElement).scrollTop;
		const el = e.target as HTMLDivElement;

		if (scrollTop < lastScrollTop) {
			autoScrollActive = false;
		} else if (scrollTop + el.clientHeight >= el.scrollHeight - 4) {
			autoScrollActive = true;
		}
		lastScrollTop = scrollTop;
	}

	$effect(() => {
		if (!scrollEl || virtualizer) return;
		virtualizer = createVirtualizer<HTMLDivElement, Element>({
			count: filteredCount(),
			...virtualizerOptions
		});
	});

	$effect(() => {
		if (!scrollEl) return;
		scrollEl.addEventListener('scroll', onScroll);
		return () => scrollEl?.removeEventListener('scroll', onScroll);
	});

	$effect(() => {
		const count = filteredCount();
		if (!virtualizer) return;
		untrack(() => {
			$virtualizer?.setOptions({ count, ...virtualizerOptions });
			$virtualizer?._willUpdate();
		});
	});

	$effect(() => {
		const count = filteredCount();
		if (!autoScrollActive) {
			previousLogCount = count;
			return;
		}
		if (count > previousLogCount && virtualizer) {
			const isInitialScroll = previousLogCount === 0;
			if (!isInitialScroll && isInitialized) {
				doScroll(count - 1);
			}
		}
		previousLogCount = count;
	});

	$effect(() => {
		if (isInitialized || !virtualizer) return;
		const totalSize = $virtualizer?.getTotalSize() || 0;
		if (totalSize > 0) {
			isInitialized = true;
			doScroll(filteredCount() - 1);
		}
	});

	function scrollToBottom() {
		const count = filteredCount();
		if (virtualizer && count > 0) {
			doScroll(count - 1);
			autoScrollActive = true;
		}
	}

	function exportLogs() {
		const logsToExport = filteredLogs();
		const data = JSON.stringify(logsToExport, null, 2);
		const filename = `logs-${new Date().toISOString().slice(0, 19).replace(/[:T]/g, '-')}.json`;
		const blob = new Blob([data], { type: 'text/plain' });
		const url = URL.createObjectURL(blob);
		const a = document.createElement('a');
		a.href = url;
		a.download = filename;
		document.body.appendChild(a);
		a.click();
		document.body.removeChild(a);
		URL.revokeObjectURL(url);
	}

	function measureEl(el: HTMLElement) {
		$virtualizer?.measureElement(el);
		return { destroy() {} };
	}

	onMount(() => {
		const savedLogLevels = localStorage.getItem('logviewer-levels');
		if (savedLogLevels) {
			logLevels = JSON.parse(savedLogLevels);
		}
		timeUpdateInterval = setInterval(() => {
			currentTime = new Date();
		}, 1000);
	});

	onDestroy(() => {
		if (timeUpdateInterval) clearInterval(timeUpdateInterval);
	});
</script>

<div class="flex h-full flex-col px-5 py-4 text-base-content">
	<div class="flex flex-wrap items-center justify-between gap-3 pb-3">
		<div>
			<h1 class="page-title">Logs</h1>
			<p class="page-sub">Real-time device logs via WebSocket.</p>
		</div>
	</div>

	<!-- Toolbar -->
	<div class="panel mb-3 space-y-3 p-3">
		<div class="flex items-center gap-2">
			<div class="relative flex-1">
				<span class="pointer-events-none absolute left-3 top-1/2 -translate-y-1/2 text-muted">
					<Icon name="search" size={15} />
				</span>
				<input
					type="text"
					placeholder="Search logs..."
					class="input pl-9"
					bind:value={searchText}
					aria-label="Search logs"
				/>
			</div>
			<div class="flex shrink-0 items-center gap-2">
				<select
					class="select w-auto min-w-[96px]"
					aria-label="Device log level"
					value={sysLogLevel}
					onchange={(e) => {
						ws.send({
							type: 'set_log_level',
							data: Number((e.target as HTMLSelectElement).value)
						});
					}}
				>
					<option value="0">NONE</option>
					<option value="1">ERROR</option>
					<option value="2">WARN</option>
					<option value="3">INFO</option>
					<option value="4">DEBUG</option>
					<option value="5">VERBOSE</option>
				</select>
				<button
					type="button"
					class="btn btn-ghost btn-sm btn-square sm:hidden"
					onclick={() => (toolbarExpanded = !toolbarExpanded)}
					aria-label="Toggle filters"
					aria-expanded={toolbarExpanded}
				>
					<Icon name="chevron" size={16} class={toolbarExpanded ? 'rotate-180' : ''} />
				</button>
			</div>
		</div>

		<div class="{toolbarExpanded ? 'block' : 'hidden'} sm:block">
			<div class="flex flex-col gap-3 border-t border-line pt-3 sm:flex-row sm:items-end sm:justify-between">
				<div class="flex flex-wrap items-center gap-1.5">
					<span class="text-xs text-muted">Filter:</span>
					{#each Object.keys(logLevels) as level}
						<button
							type="button"
							onclick={() => toggleLogLevel(level as LogLevel)}
							class="badge cursor-pointer border-0 {getLogLevelBadgeStyle(level as LogLevel, logLevels[level as LogLevel])}"
							aria-pressed={logLevels[level as LogLevel]}
						>
							{level}
						</button>
					{/each}
				</div>
				<div class="flex flex-wrap items-center justify-end gap-2">
					<label class="flex items-center gap-2 text-xs text-muted">
						<span>Backlog Size</span>
						<input
							type="number"
							min="0"
							max="65535"
							placeholder="Backlog Max Size"
							class="input w-24"
							value={backLogMaxSize}
							oninput={(e) => {
								const rawValue = (e.currentTarget as HTMLInputElement).value;
								clearTimeout(debounceTimer);
								if (rawValue.trim() === '') return;
								debounceTimer = setTimeout(() => {
									ws.send({
										type: 'set_backlog_max_size',
										data: Number(rawValue)
									});
								}, 500);
							}}
						/>
					</label>
					<div class="flex gap-1">
						<button type="button" onclick={exportLogs} class="btn btn-sm">
							Export
						</button>
						<button type="button" onclick={clearLogs} class="btn btn-sm">
							Clear
						</button>
					</div>
				</div>
			</div>
		</div>
	</div>

	<!-- Live Logs -->
	<div class="flex min-h-0 flex-1 flex-col overflow-hidden rounded-xl border border-line bg-surface">
		<div class="flex items-center justify-between gap-3 border-b border-line px-4 py-2.5">
			<div class="flex items-center gap-2">
				<span class="font-medium">Live Logs</span>
				<span class="badge">{filteredCount()}</span>
			</div>
			<label class="flex cursor-pointer items-center gap-2 text-xs">
				<input
					type="checkbox"
					class="switch"
					bind:checked={autoScrollActive}
					aria-label="Toggle auto-scroll"
				/>
				<span class="text-muted">Auto-scroll</span>
			</label>
		</div>

		<div class="relative flex-1 overflow-hidden">
			{#if filteredCount() === 0}
				<div class="absolute inset-0 flex items-center justify-center text-sm text-muted">
					No logs to display
				</div>
			{:else}
				<div class="absolute inset-0 overflow-y-auto p-2 font-mono text-sm" bind:this={scrollEl}>
					{#if virtualizer}
						<div style="height: {$virtualizer?.getTotalSize()}px; width: 100%; position: relative;">
							{#each $virtualizer?.getVirtualItems() as virtualRow (virtualRow.index)}
								{@const item = filteredLogs()[virtualRow.index]}
								<div
									style="position: absolute; top: 0; left: 0; width: 100%; transform: translateY({virtualRow.start}px);"
									data-index={virtualRow.index}
									use:measureEl
								>
									<div class="mb-1 w-full last:mb-0">
										<button
											type="button"
											class="flex w-full cursor-pointer items-center justify-between gap-3 rounded-lg border border-line bg-base-200 p-2.5 text-left transition-colors hover:bg-base-300"
											onclick={() => (item.expanded = !item?.expanded)}
										>
											<div class="flex min-w-0 flex-1 items-center gap-2">
												<span class="shrink-0 transition-transform {item?.expanded ? 'rotate-90' : ''}">
													<Icon name="chevron" size={14} />
												</span>
												<span class="shrink-0 text-[11px] font-bold {getLogLevelColor(item?.level)}">
													{item?.level}
												</span>
												<span class="badge shrink-0 font-mono text-[10px]">{item?.tag}</span>
												<span class="line-clamp-1 text-xs break-all text-base-content/80">{item?.msg}</span>
											</div>
											<span class="shrink-0 whitespace-nowrap text-[11px] text-muted" title={item?.localts}>
												{formatRelativeTime(item?.localts)}
											</span>
										</button>
										{#if item?.expanded}
											<div class="rounded-b-lg border border-t-0 border-line bg-base-200/60 p-3 text-[11px]" transition:fade={{ duration: 150 }}>
												<div class="space-y-1 text-muted">
													<p><span class="font-semibold">RTC Timestamp:</span> {item.uptime}</p>
													<p><span class="font-semibold">Boot Timestamp:</span> {item.ts}</p>
													<p class="mt-2 whitespace-pre-wrap break-all text-base-content">{item.msg}</p>
												</div>
											</div>
										{/if}
									</div>
								</div>
							{/each}
						</div>
					{/if}
				</div>
			{/if}
		</div>
	</div>

	{#if !atBottom() && !autoScrollActive && filteredCount() > 0}
		<div class="fixed bottom-16 right-6 z-10" transition:fade={{ duration: 200 }}>
			<button type="button" onclick={scrollToBottom} class="btn btn-primary btn-square shadow-lg" aria-label="Scroll to bottom">
				<Icon name="chevron" size={18} class="rotate-90" />
			</button>
		</div>
	{/if}
</div>
