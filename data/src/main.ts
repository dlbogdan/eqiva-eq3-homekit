import { mount } from 'svelte';
import App from './App.svelte';
import appCss from './app.css?inline';

const style = document.createElement('style');
style.textContent = appCss;
document.head.append(style);

const app = mount(App, {
  target: document.getElementById('app')!,
});

document.getElementById('startup')?.remove();
const url = new URL(location.href);
if (url.searchParams.has('loadRetry')) {
  url.searchParams.delete('loadRetry');
  history.replaceState(history.state, '', url.pathname + url.search + url.hash);
}

export default app;
