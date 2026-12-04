#!/usr/bin/env node
// One WebSocket round trip against the board, one JSON line printed per answer.
//
// Why this exists: the board's own identity - which firmware version is running,
// which OTA slot is live, which slot the next update will be written to - is only
// served over /ws (`sysinfo`, `ota_info`). There is no GET that carries the
// firmware version, and an over-the-air update is worthless without a way to prove
// afterwards which build the board is actually running.
//
// usage: eq3_ws.mjs <host> <type> [<type> ...]      e.g. sysinfo ota_info
//
// Runs on node (>=22, global WebSocket) or bun. Exits 0 when every requested type
// was answered, 1 otherwise, so a caller can branch on it.

const [host, ...types] = process.argv.slice(2);
if (!host || types.length === 0) {
  console.error('usage: eq3_ws.mjs <host> <type> [<type> ...]');
  process.exit(2);
}

const timeoutMs = Number(process.env.EQ3_WS_TIMEOUT_MS || 6000);
const want = new Set(types);
const got = new Map();

let socket;
try {
  socket = new WebSocket(`ws://${host}/ws`);
} catch (err) {
  console.error(`cannot open a WebSocket to ${host}: ${err.message}`);
  process.exit(1);
}

const timer = setTimeout(() => finish('timed out waiting for ' + [...want].join(', ')), timeoutMs);

function finish(reason) {
  clearTimeout(timer);
  for (const type of types) {
    if (got.has(type)) {
      console.log(JSON.stringify(got.get(type)));
    } else {
      console.error(`no answer to "${type}" from ${host} (${reason})`);
    }
  }
  // Wait for the close handshake before exiting. Exiting with the socket still
  // open kills the TCP connection, and this board counts every WebSocket client
  // against max_open_sockets = 4 with lru_purge_enable on: a client that is not
  // removed cleanly occupies a slot, and once the pool is full the server reaps
  // whatever connection it likes best - which during an update is the upload. That
  // is how a push died at 5,592 of 1,835,008 bytes with `error in recv : 104`
  // (peer reset) on 2026-12-04 while the board's own log said "Removed WebSocket
  // client fd=56, remaining: 2" one second later.
  try {
    socket.close();
  } catch {}
  setTimeout(() => process.exit(want.size === 0 ? 0 : 1), 250).unref?.();
}

socket.addEventListener('open', () => {
  for (const type of types) socket.send(JSON.stringify({ type }));
});

socket.addEventListener('message', (event) => {
  let frame;
  try {
    frame = JSON.parse(typeof event.data === 'string' ? event.data : event.data.toString());
  } catch {
    return; // the log stream and non-JSON frames share this socket
  }
  // The board also broadcasts on its own (metrics every second, ota_status during
  // an upload), so only the frame that answers one of our requests counts.
  if (frame && typeof frame.type === 'string' && want.has(frame.type)) {
    want.delete(frame.type);
    got.set(frame.type, frame);
    if (want.size === 0) finish('all requested types answered');
  }
});

socket.addEventListener('error', (event) => finish(`socket error: ${event.message || 'unreachable'}`));
socket.addEventListener('close', (event) => finish(`closed with code ${event.code}`));
