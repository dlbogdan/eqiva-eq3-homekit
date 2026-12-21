<script lang="ts">
	import { onMount, onDestroy, untrack } from 'svelte';
	import { fade } from 'svelte/transition';
	import type { LogEntry, LogLevel } from '$lib/types/api';
	import ws from '$lib/services/ws.js';
	import { systemInfo } from '$lib/stores/system.svelte';
	import { clearLogs, logs } from '$lib/stores/logs.svelte';
	import { notifications } from '$lib/stores/notifications.svelte.js';
	import { confirm } from '$lib/stores/confirm.svelte';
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

	/** Device timestamp in ms since epoch; falls back to client receive time. */
	function deviceTimeMs(log: LogEntry): number {
		const ts = Number(log.ts);
		if (Number.isFinite(ts) && ts > 0) return ts < 1e12 ? ts * 1000 : ts;
		const received = new Date(log.localts).getTime();
		return Number.isFinite(received) ? received : 0;
	}

	function formatRelativeTime(ms: number) {
		if (!ms) return 'unknown';
		const diffInSeconds = Math.floor((currentTime.getTime() - ms) / 1000);
		if (diffInSeconds < 5) return 'just now';
		if (diffInSeconds < 60) return `${diffInSeconds}s ago`;
		if (diffInSeconds < 3600) return `${Math.floor(diffInSeconds / 60)}m ago`;
		if (diffInSeconds < 86400) return `${Math.floor(diffInSeconds / 3600)}h ago`;
		return new Date(ms).toLocaleDateString();
	}

	function formatTime(ms: number, full = false) {
		if (!ms) return 'unknown';
		const d = new Date(ms);
		return full ? d.toLocaleString() : d.toLocaleTimeString();
	}

	function formatUptime(ms: number) {
		if (!Number.isFinite(ms) || ms < 0) return 'unknown';
		const totalSeconds = Math.floor(ms / 1000);
		const days = Math.floor(totalSeconds / 86400);
		const hours = Math.floor((totalSeconds % 86400) / 3600);
		const minutes = Math.floor((totalSeconds % 3600) / 60);
		const seconds = totalSeconds % 60;
		const pad = (n: number) => String(n).padStart(2, '0');
		if (days > 0) return `${days}d ${pad(hours)}h ${pad(minutes)}m`;
		return `${pad(hours)}:${pad(minutes)}:${pad(seconds)}`;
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

	function changeLogLevel(event: Event) {
		const select = event.currentTarget as HTMLSelectElement;
		const level = Number(select.value);
		const sent = ws.send({ type: 'set_log_level', data: level });
		if (sent) {
			notifications.addSuccess('Log level updated.');
		} else {
			select.value = sysLogLevel;
			notifications.addError('WebSocket is disconnected.');
		}
	}

	function scheduleBacklogChange(event: Event) {
		const input = event.currentTarget as HTMLInputElement;
		const rawValue = input.value;
		clearTimeout(debounceTimer);
		if (rawValue.trim() === '') return;
		const value = Number(rawValue);
		if (!Number.isInteger(value) || value < 0 || value > 65535) {
			notifications.addError('Backlog size must be a whole number between 0 and 65535.');
			return;
		}
		debounceTimer = setTimeout(() => {
			const sent = ws.send({ type: 'set_backlog_max_size', data: value });
			if (sent) {
				notifications.addSuccess(`Backlog size: ${value}.`);
			} else {
				input.value = backLogMaxSize;
				notifications.addError('WebSocket is disconnected.');
			}
		}, 500);
	}

	function exportLogs() {
		const logsToExport = filteredLogs();
		const data = JSON.stringify(logsToExport, null, 2);
		const filename = `logs-${new Date().toISOString().slice(0, 19).replace(/[:T]/g, '-')}.json`;
		const blob = new Blob([data], { type: 'application/json' });
		const url = URL.createObjectURL(blob);
		const a = document.createElement('a');
		a.href = url;
		a.download = filename;
		document.body.appendChild(a);
		a.click();
		document.body.removeChild(a);
		URL.revokeObjectURL(url);
	}

	async function clearAllLogs() {
		if (logs.length === 0) return;
		const ok = await confirm({
			title: 'Clear logs?',
			message: `Remove ${logs.length} log ${logs.length === 1 ? 'entry' : 'entries'} from this view? The board keeps its own backlog.`,
			confirmLabel: 'Clear logs',
			danger: true
		});
		if (ok) clearLogs();
	}

	function measureEl(el: HTMLElement) {
		$virtualizer?.measureElement(el);
		return { destroy() {} };
	}

	onMount(() => {
		const savedLogLevels = localStorage.getItem('logviewer-levels');
		if (savedLogLevels) {
			try {
				logLevels = { ...logLevels, ...JSON.parse(savedLogLevels) };
			} catch {
				/* ignore corrupt preference */
			}
		}
		timeUpdateInterval = setInterval(() => {
			currentTime = new Date();
		}, 1000);
	});

	onDestroy(() => {
		if (timeUpdateInterval) clearInterval(timeUpdateInterval);
		clearTimeout(debounceTimer);
	});
</script>

<div class="mx-auto flex h-full w-full max-w-[1120px] flex-col px-5 py-4 text-base-content">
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
					autocapitalize="none"
					autocorrect="off"
					spellcheck="false"
				/>
			</div>
			<div class="flex shrink-0 items-center gap-2">
				<select
					class="select w-auto min-w-[96px]"
					aria-label="Device log level"
					value={sysLogLevel}
					onchange={changeLogLevel}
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
				<div class="flex flex-wrap items-center gap-1.5" role="group" aria-label="Filter by log level">
					<span class="text-xs text-muted">Filter:</span>
					{#each Object.keys(logLevels) as level}
						<button
							type="button"
							onclick={() => toggleLogLevel(level as LogLevel)}
							class="badge filter-chip cursor-pointer border-0 {getLogLevelBadgeStyle(level as LogLevel, logLevels[level as LogLevel])}"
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
							step="1"
							placeholder="200"
							class="input w-24"
							value={backLogMaxSize}
							oninput={scheduleBacklogChange}
							autocomplete="off"
						/>
					</label>
					<div class="flex gap-1">
						<button type="button" onclick={exportLogs} class="btn btn-sm" disabled={filteredCount() === 0}>
							Export
						</button>
						<button type="button" onclick={clearAllLogs} class="btn btn-sm" disabled={logs.length === 0}>
							Clear
						</button>
					</div>
				</div>
			</div>
		</div>
	</div>

	<!-- Live Logs -->
	<div class="relative flex min-h-0 flex-1 flex-col overflow-hidden rounded-xl border border-line bg-surface">
		<div class="flex items-center justify-between gap-3 border-b border-line px-4 py-2.5">
			<div class="flex items-center gap-2">
				<h2 class="font-medium">Live Logs</h2>
				<span class="badge" title="Shown / total buffered logs">
					{filteredCount()}{#if filteredCount() !== logs.length} / {logs.length}{/if}
				</span>
			</div>
			<label class="flex cursor-pointer items-center gap-2 text-xs">
				<input
					type="checkbox"
					class="switch"
					bind:checked={autoScrollActive}
					aria-label="Follow new logs automatically"
				/>
				<span class="text-muted">Auto-scroll</span>
			</label>
		</div>

		<div class="relative flex-1 overflow-hidden">
			{#if filteredCount() === 0}
				<div class="absolute inset-0 flex items-center justify-center px-4 text-center text-sm text-muted" role="status">
					{logs.length === 0 ? 'No logs to display' : 'No logs match the current filters'}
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
											class="flex w-full cursor-pointer flex-wrap items-center gap-x-2 gap-y-1 rounded-lg border border-line bg-base-200 p-2.5 text-left transition-colors hover:bg-base-300 sm:flex-nowrap sm:gap-3"
											onclick={() => (item.expanded = !item?.expanded)}
											aria-expanded={item?.expanded ?? false}
										>
											<span class="shrink-0 transition-transform {item?.expanded ? 'rotate-90' : ''}">
												<Icon name="chevron" size={14} />
											</span>
											<span class="shrink-0 text-[11.5px] font-bold {getLogLevelColor(item?.level)}">
												{item?.level}
											</span>
											<span class="badge shrink-0 font-mono text-[11.5px]">{item?.tag}</span>
											<span class="order-last line-clamp-2 w-full pl-6 text-xs break-all text-base-content/80 sm:order-none sm:line-clamp-1 sm:min-w-0 sm:flex-1 sm:pl-0">
												{item?.msg}
											</span>
											<span
												class="ml-auto shrink-0 whitespace-nowrap text-[11.5px] text-muted sm:ml-0"
												title={formatTime(deviceTimeMs(item), true)}
											>
												{formatRelativeTime(deviceTimeMs(item))}
											</span>
										</button>
										{#if item?.expanded}
											<div class="rounded-b-lg border border-t-0 border-line bg-base-200/60 p-3 text-xs" transition:fade={{ duration: 150 }}>
												<div class="space-y-1 text-muted">
													<p><span class="font-semibold">Device time:</span> {formatTime(deviceTimeMs(item))} <span class="opacity-70">({formatTime(deviceTimeMs(item), true)})</span></p>
													<p><span class="font-semibold">Uptime:</span> {formatUptime(item.uptime)}</p>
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

			{#if !atBottom() && !autoScrollActive && filteredCount() > 0}
				<div class="pointer-events-none absolute inset-x-0 bottom-4 z-10 flex justify-end px-4" transition:fade={{ duration: 200 }}>
					<button
						type="button"
						onclick={scrollToBottom}
						class="btn btn-primary btn-square pointer-events-auto shadow-lg"
						aria-label="Scroll to bottom"
					>
						<Icon name="chevron" size={18} class="rotate-90" />
					</button>
				</div>
			{/if}
		</div>
	</div>
</div>
