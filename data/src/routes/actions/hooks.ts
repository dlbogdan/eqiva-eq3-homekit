import type { Hooks } from 'sv-router';
import { navigate } from 'sv-router/generated';

export default {
	beforeLoad() {
		throw navigate('/triggers');
	}
} satisfies Hooks;
