import { runSetupHandoff, READY_POLL_INTERVAL_MS, type HandoffPhase } from '$lib/services/setupHandoff';

/**
 * The state of the last step of Wi-Fi setup, held outside any one component because the
 * app starts it from a route hook and then renders it wherever the person is looking.
 */
export const setupHandoff = $state<{
  phase: HandoffPhase;
  boardUrl: string;
  message: string;
  polls: number;
}>({ phase: 'idle', boardUrl: '', message: '', polls: 0 });

/**
 * End the setup access point and follow the board onto the home network.
 *
 * Deliberately idempotent: a hook can be re-entered (a back swipe, a reload that keeps
 * the query) and asking the board twice is at best a second restart.
 */
export function startSetupHandoff(): void {
  if (setupHandoff.phase !== 'idle') {
    return;
  }
  setupHandoff.phase = 'finishing';
  void runSetupHandoff({
    fetch: (url, init) => window.fetch(url, init),
    navigate: (url) => window.location.replace(url),
    wait: (ms) => new Promise((resolve) => setTimeout(resolve, ms)),
    onPolls: (polls) => {
      setupHandoff.polls = polls;
    },
    onPhase: (phase, boardUrl) => {
      setupHandoff.phase = phase;
      setupHandoff.boardUrl = boardUrl;
    },
  }).then((outcome) => {
    setupHandoff.phase = outcome.phase;
    setupHandoff.boardUrl = outcome.boardUrl;
    setupHandoff.message = outcome.message;
  });
}

export const setupHandoffWaitMs = READY_POLL_INTERVAL_MS;
