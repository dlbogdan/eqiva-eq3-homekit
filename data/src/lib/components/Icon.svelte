<script lang="ts">
	let {
		name,
		size = 18,
		stroke = 1.8,
		class: className = ''
	}: { name: string; size?: number; stroke?: number; class?: string } = $props();

	const paths: Record<string, string> = {
		overview: 'M4 4h6v6H4zM14 4h6v6h-6zM4 14h6v6H4zM14 14h6v6h-6z',
		lock: 'M7 11V8a5 5 0 0 1 10 0v3M5 11h14v9H5zM12 15v2',
		keypad: 'M4 5h16v14H4zM8 9h.01M12 9h.01M16 9h.01M8 13h.01M12 13h.01M16 13h.01M9 17h6',
		home: 'M3 11l9-7 9 7M5 10v10h5v-6h4v6h5V10',
		mqtt: 'M4.5 10a7 7 0 0 1 7-7M8 13a3.5 3.5 0 0 1 3.5-3.5M4.5 17h.01M9 17h.01M14 17h.01M18.5 17h.01',
		chip: 'M7 7h10v10H7zM9 7V4M12 7V4M15 7V4M9 20v-3M12 20v-3M15 20v-3M7 9H4M7 12H4M7 15H4M20 9h-3M20 12h-3M20 15h-3',
		zap: 'M13 2L4 14h6l-1 8 9-12h-6z',
		settings: 'M12 9a3 3 0 1 0 0 6 3 3 0 0 0 0-6zM19.4 15a1.7 1.7 0 0 0 .34 1.88l.06.06-1.42 1.42-.06-.06a1.7 1.7 0 0 0-1.88-.34 1.7 1.7 0 0 0-1.03 1.56V21h-2v-.08a1.7 1.7 0 0 0-1.03-1.56 1.7 1.7 0 0 0-1.88.34l-.06.06-1.42-1.42.06-.06A1.7 1.7 0 0 0 8.6 15a1.7 1.7 0 0 0-1.56-1.03H7v-2h.04A1.7 1.7 0 0 0 8.6 10.9a1.7 1.7 0 0 0-.34-1.88l-.06-.06 1.42-1.42.06.06a1.7 1.7 0 0 0 1.88.34A1.7 1.7 0 0 0 12.6 6.4V6.3h2v.1a1.7 1.7 0 0 0 1.03 1.54 1.7 1.7 0 0 0 1.88-.34l.06-.06 1.42 1.42-.06.06a1.7 1.7 0 0 0-.34 1.88 1.7 1.7 0 0 0 1.56 1.03H21v2h-.05A1.7 1.7 0 0 0 19.4 15z',
		update: 'M12 3v12M7 8l5-5 5 5M4 16v4h16v-4',
		logs: 'M5 4h14v16H5zM8 8h8M8 12h8M8 16h5',
		sun: 'M12 8a4 4 0 1 0 0 8 4 4 0 0 0 0-8zM12 2v2M12 20v2M4.93 4.93l1.42 1.42M17.65 17.65l1.42 1.42M2 12h2M20 12h2M4.93 19.07l1.42-1.42M17.65 6.35l1.42-1.42',
		moon: 'M20 14.5A8 8 0 0 1 9.5 4 8 8 0 1 0 20 14.5z',
		search: 'M11 4a7 7 0 1 0 0 14 7 7 0 0 0 0-14zM20 20l-4-4',
		menu: 'M4 6h16M4 12h16M4 18h16',
		x: 'M6 6l12 12M18 6L6 18',
		check: 'M5 12l4 4L19 6',
		alert: 'M12 4l9 16H3zM12 10v4M12 17h.01',
		info: 'M12 3a9 9 0 1 0 0 18 9 9 0 0 0 0-18zM12 11v5M12 8h.01',
		wifi: 'M4 9a13 13 0 0 1 16 0M7 12.5a8 8 0 0 1 10 0M10 16a3 3 0 0 1 4 0M12 19h.01',
		upload: 'M12 16V4M7 9l5-5 5 5M4 16v4h16v-4',
		refresh: 'M20 11a8 8 0 0 0-14.9-3M4 4v4h4M4 13a8 8 0 0 0 14.9 3M20 20v-4h-4',
		trash: 'M4 7h16M9 7V4h6v3M6 7l1 13h10l1-13M10 11v5M14 11v5',
		chevron: 'M9 6l6 6-6 6',
		plus: 'M12 5v14M5 12h14'
	};
</script>

<svg
	xmlns="http://www.w3.org/2000/svg"
	width={size}
	height={size}
	viewBox="0 0 24 24"
	fill="none"
	stroke="currentColor"
	stroke-width={stroke}
	stroke-linecap="round"
	stroke-linejoin="round"
	class={className}
	aria-hidden="true"
>
	<path d={paths[name] ?? paths.overview} />
</svg>
