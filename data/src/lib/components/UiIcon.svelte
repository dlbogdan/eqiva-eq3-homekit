<script lang="ts">
	// Inline only the icons the app uses. Raw imports stay in the current JS bundle:
	// no extra requests and currentColor follows the theme.
	import alertCircle from '../assets/ui/icons/alert-circle.svg?raw';
	import arrowRight from '../assets/ui/icons/arrow-right.svg?raw';
	import checkCircle from '../assets/ui/icons/check-circle.svg?raw';
	import clock from '../assets/ui/icons/clock.svg?raw';
	import ethernet from '../assets/ui/icons/ethernet.svg?raw';
	import fileBinary from '../assets/ui/icons/file-binary.svg?raw';
	import nfc from '../assets/ui/icons/nfc.svg?raw';
	import pause from '../assets/ui/icons/pause.svg?raw';
	import play from '../assets/ui/icons/play.svg?raw';
	import scanCard from '../assets/ui/icons/scan-card.svg?raw';
	import signal0 from '../assets/ui/icons/signal-0.svg?raw';
	import signal1 from '../assets/ui/icons/signal-1.svg?raw';
	import signal2 from '../assets/ui/icons/signal-2.svg?raw';
	import signal3 from '../assets/ui/icons/signal-3.svg?raw';
	import signal4 from '../assets/ui/icons/signal-4.svg?raw';
	import signalUnknown from '../assets/ui/icons/signal-unknown.svg?raw';
	import sliders from '../assets/ui/icons/sliders.svg?raw';
	import unlock from '../assets/ui/icons/unlock.svg?raw';

	const icons: Record<string, string> = {
		'alert-circle': alertCircle,
		'arrow-right': arrowRight,
		'check-circle': checkCircle,
		clock,
		ethernet,
		'file-binary': fileBinary,
		nfc,
		pause,
		play,
		'scan-card': scanCard,
		'signal-0': signal0,
		'signal-1': signal1,
		'signal-2': signal2,
		'signal-3': signal3,
		'signal-4': signal4,
		'signal-unknown': signalUnknown,
		sliders,
		unlock
	};

	let {
		name,
		size = 20,
		class: className = ''
	}: { name: string; size?: number; class?: string } = $props();
</script>

<span
	class="ui-svg {className}"
	style:width="{size}px"
	style:height="{size}px"
	aria-hidden="true">{@html icons[name] ?? ''}</span
>
