import { mount } from 'svelte';
import App from './App.svelte';
import './app.css';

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
