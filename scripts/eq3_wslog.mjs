// Stream whatever the board puts on its /ws socket, with wall-clock stamps.
//
// Why this exists: during an over-the-air update the board can disappear mid-push,
// and the only side that knows why is the board. With no serial console attached, the
// /ws socket is the one channel that still carries its own messages, so this records
// them - frame by frame, stamped, including the moment the socket stops answering.
//
// usage: eq3_wslog.mjs <host> [<seconds>]        default 60 s
//
// It never fails the caller: it exits 0 whether or not the socket survived, because
// the point is the transcript, not the verdict.

const [host, secsArg] = process.argv.slice(2);
if (!host) {
  console.error('usage: eq3_wslog.mjs <host> [<seconds>]');
  process.exit(2);
}
const seconds = Number(secsArg || 60);
const stamp = () => new Date().toISOString().slice(11, 23);

const socket = new WebSocket(`ws://${host}/ws`);
const timer = setTimeout(() => {
  console.log(`${stamp()} -- capture window over --`);
  try { socket.close(); } catch {}
}, seconds * 1000);

socket.addEventListener('open', () => console.log(`${stamp()} -- connected to ws://${host}/ws --`));
socket.addEventListener('message', (event) => {
  const text = typeof event.data === 'string' ? event.data : Buffer.from(event.data).toString();
  console.log(`${stamp()} ${text.length > 400 ? text.slice(0, 400) + ' …' : text}`);
});
socket.addEventListener('error', (event) => {
  console.log(`${stamp()} -- socket error: ${event.message || 'unreachable'} --`);
});
socket.addEventListener('close', (event) => {
  console.log(`${stamp()} -- closed, code ${event.code} --`);
  clearTimeout(timer);
});
