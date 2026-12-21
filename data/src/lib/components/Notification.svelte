<script lang="ts">
	import { notifications } from '../stores/notifications.svelte.js';
	import type { NotificationType } from '../types/api';
	import Icon from './Icon.svelte';

	function getAlertClass(type: NotificationType): string {
		switch (type) {
			case 'success':
				return 'alert-success';
			case 'error':
				return 'alert-error';
			case 'warning':
				return 'alert-warning';
			default:
				return 'alert-info';
		}
	}

	function getIcon(type: NotificationType): string {
		return type === 'success' ? 'check' : type === 'info' ? 'info' : 'alert';
	}
</script>

<div class="toast" role="region" aria-label="Notifications">
	{#each notifications.notifications as notification (notification.id)}
		<div
			class="alert {getAlertClass(notification.type)} shadow-lg"
			role={notification.type === 'error' || notification.type === 'warning' ? 'alert' : 'status'}
			aria-atomic="true"
		>
			<Icon name={getIcon(notification.type)} size={16} class="mt-0.5 shrink-0" />
			<span class="min-w-0 flex-1">{notification.message}</span>
			<button
				type="button"
				class="btn btn-ghost btn-xs btn-square shrink-0"
				onclick={() => notifications.remove(notification.id)}
				aria-label="Close notification"
			>
				<Icon name="x" size={14} />
			</button>
		</div>
	{/each}
</div>
