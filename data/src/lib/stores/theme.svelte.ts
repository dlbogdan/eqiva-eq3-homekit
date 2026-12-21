type ThemeName = 'light' | 'dark';

let currentTheme: ThemeName = $state<ThemeName>('light');
const isDark = $derived(currentTheme === 'dark');

function getCurrentTheme(): ThemeName {
	return currentTheme;
}

function setTheme(theme: ThemeName) {
	currentTheme = theme;
	localStorage.setItem('theme', theme);
	document.documentElement.setAttribute('data-theme', theme);
	document
		.querySelector('meta[name="theme-color"]')
		?.setAttribute('content', theme === 'dark' ? '#0e141b' : '#f4f6f9');
}

function toggleTheme() {
	setTheme(currentTheme === 'light' ? 'dark' : 'light');
}

function initTheme() {
	const stored = localStorage.getItem('theme');
	if (stored === 'dark' || stored === 'dracula') {
		setTheme('dark');
	} else if (stored === 'light' || stored === 'autumn') {
		setTheme('light');
	} else {
		const prefersDark =
			typeof window !== 'undefined' &&
			window.matchMedia?.('(prefers-color-scheme: dark)').matches;
		setTheme(prefersDark ? 'dark' : 'light');
	}
}



export { getCurrentTheme, toggleTheme, initTheme };
