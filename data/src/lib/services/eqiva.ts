/**
 * The board's EQIVA endpoints.
 *
 * Every URL here is relative on purpose. The page may have been served by the
 * access point at 192.168.4.1 or by the board on the home network, and a phone
 * joined to an access point with no internet still has cellular: a hard-coded
 * address can be routed away from the board and fail in a way that looks like
 * the board is broken. Relative means "whoever served this page answers".
 *
 * The same endpoints are registered in both route tables (LAN and captive
 * portal), so this file works in either, with no mode detection.
 */

export interface EqivaTimings {
  total: number;
  scan: number;
  connect: number;
  discover: number;
  subscribe: number;
  sessionInit: number;
  action: number;
  close: number;
}

export interface EqivaJob {
  /** 0 = reconcile, 1 = status read, 2 = pairing. */
  trigger: number;
  stage: string;
  error: string;
  /** The lock's own status code: -1 none, 0 unknown, 1 moving, 2 unlocked, 3 locked, 4 opened. */
  lockStatus: number;
  timingsMs: EqivaTimings;
  notifyFragments: number;
  /** Only present when the session got a reading; absent on a failed scan. */
  bleRssi?: number;
  wifiRssi?: number;
}

export interface EqivaStatus {
  registered: boolean;
  credentialConfirmed: boolean;
  pendingPairing: boolean;
  pairingInProgress?: boolean;
  credentialSuspect: boolean;
  linkUp: boolean;
  address?: string;
  userId?: number;
  /** HomeSpan lockStates: -1 never verified. */
  verifiedState: number;
  verifiedAgeMs?: number;
  pollIntervalSec: number;
  /** Whether a lock-layer target state may move the bolt. Safety-relevant. */
  autoActuation: boolean;
  persistentLink: boolean;
  cccdMode: string;
  followUpInMs?: number;
  /** Where the board lives on the home network, e.g. `http://10.9.30.144/`. */
  boardUrl?: string;
  /** Whether this answer came from a client on the board's own setup access point. */
  viaSetupAp?: boolean;
  /**
   * Present once, on the answer that ends onboarding: the lock is registered and this
   * page was reached over the setup access point. The board closes that access point
   * and restarts a second later, so anything the page still needs must be in this
   * answer.
   */
  onboardingComplete?: boolean;
  lastJob: EqivaJob;
  counters: { jobsRun: number; jobsFailed: number; jobsDropped: number };
  memory?: {
    internalFree: number;
    internalLargestBlock: number;
    internalLowWater: number;
    workerStackFreeBytes: number;
  };
}

export interface EqivaAck {
  success: boolean;
  queued?: boolean;
  message?: string;
  error?: string;
  /** On /eqiva/forget: whether a credential is still stored afterwards. */
  registered?: boolean;
}

async function request<T>(path: string, init?: RequestInit): Promise<T> {
  let response: Response;
  try {
    response = await fetch(path, init);
  } catch (err) {
    // On a captive network this usually means the phone roamed back to cellular
    // or dropped the access point, not that the board is down.
    throw new Error(`Could not reach the board (${err instanceof Error ? err.message : 'network error'}).`);
  }
  let body: unknown = null;
  try {
    body = await response.json();
  } catch {
    /* some error replies are not JSON; fall through to the status code */
  }
  const record = (body ?? {}) as Record<string, unknown>;
  if (!response.ok || record.success === false) {
    const detail = typeof record.error === 'string' ? record.error : `HTTP ${response.status}`;
    throw new Error(detail);
  }
  return body as T;
}

export function getEqivaStatus(): Promise<EqivaStatus> {
  return request<EqivaStatus>('/eqiva/status');
}

/**
 * Queue a Key Card registration. The board parses the code itself and refuses
 * anything without a lock address, so the client never chooses a door.
 */
export function eqivaPair(card: string, name?: string): Promise<EqivaAck> {
  return request<EqivaAck>('/eqiva/pair', {
    method: 'POST',
    headers: { 'Content-Type': 'application/json' },
    // JSON, not form-encoded: the board's parser rejects a form body.
    body: JSON.stringify(name ? { card, name } : { card }),
  });
}

export function eqivaAction(action: 'status' | 'lock' | 'unlock'): Promise<EqivaAck> {
  return request<EqivaAck>('/eqiva/action', {
    method: 'POST',
    headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify({ action }),
  });
}

/**
 * Erase the board's stored credential. Deliberately requires a confirmation the
 * UI has to earn. This only forgets on the board's side: the lock is not sent a
 * delete, it keeps the user slot, and no known EQIVA message removes a user.
 */
export function eqivaForget(): Promise<EqivaAck> {
  return request<EqivaAck>('/eqiva/forget', {
    method: 'POST',
    headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify({ confirm: true }),
  });
}

/**
 * Error names from eqiva::errorName() as instructions rather than vocabulary.
 * Unknown names fall through to the raw word, which is still better than a
 * spinner.
 */
export function explainEqivaError(error: string): string {
  switch (error) {
    case 'ok':
      return '';
    case 'pairing-mode-expired':
      return 'The lock did not answer as a pairing target. Hold its button until it signals pairing mode, then register again.';
    case 'pairing-rejected':
      return 'The lock refused this card. Check the code against the card, and note that a lock has a limited number of user slots.';
    case 'no-free-user-slot':
      return 'The lock has no free user slot. Remove a user in the vendor app, or erase this registration and re-register.';
    case 'peer-not-found':
      return 'The lock never answered. Bring the board within a metre or two, and try again right after the lock has been touched - it stops advertising when idle.';
    case 'radio-unavailable':
      return 'The board\u2019s Bluetooth radio did not start. This is a firmware problem, not a lock problem.';
    case 'authentication-failed':
      return 'The lock rejected our credential. It has to be registered again.';
    case 'bad-credential':
      return 'The stored credential is unusable; register the card again.';
    case 'timeout':
      return 'The lock stopped answering mid-session. Try again, and stay close to it.';
    case 'link-lost':
      return 'The lock closed the connection during the exchange. Try again.';
    case 'not-registered':
      return 'No lock is registered on this board yet - scan the Key Card first.';
    case 'session-rejected':
      return 'The lock ended the session before answering. Try again, close to the lock.';
    case 'protocol-error':
    case 'unexpected-message':
      return 'The lock sent something unexpected. Try again; if it repeats, it is a firmware problem to report.';
    case 'security-counter-replay':
      return 'The lock rejected our message as a replay. Read the lock once to resynchronise, then retry.';
    case 'no-resources':
    case 'link-busy':
    case 'busy':
      return 'The board is busy with another Bluetooth job. Wait a few seconds and try again.';
    case 'command-expired':
      return 'The request waited too long in the queue and was dropped, so nothing was sent to the lock.';
    default:
      return `The board reported: ${error}`;
  }
}
