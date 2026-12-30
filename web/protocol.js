// The tracker's serial console: parsing, validation and a command queue. No page code here,
// so that test/protocol.test.js can run it in Node.

export const DEFAULTS = [
  { hz: 2305100000, callsign: "4FSKTEST", attenuation: 28 },
  { hz: 5762000000, callsign: "4FSKTEST", attenuation: 50 },
];
export const MIN_ATTENUATION = 20; // more output than this only adds heat (NOTES.md)
export const MAX_ATTENUATION = 120; // the firmware's limit
const RANGES = [[2200000000, 2500000000], [5150000000, 5925000000]]; // valid_frequency() in main.c

export function mhzToHz(text) {
  const match = /^\s*(\d{4})(?:[.,](\d{0,6}))?\s*$/.exec(text);
  return match ? Number(match[1]) * 1000000 + Number((match[2] || "").padEnd(6, "0")) : NaN;
}

export function hzToMhz(hz) {
  return (hz / 1e6).toFixed(6).replace(/0{1,3}$/, "");
}

// Returns what is wrong, or "" if the slot can be sent.
export function slotProblem(slot) {
  if (!/^[-/A-Za-z0-9]{1,15}$/.test(slot.callsign)) {
    return "Callsign: 1 to 15 letters, digits, - or /";
  }
  if (slot.hz !== 0 && !RANGES.some(([low, high]) => slot.hz >= low && slot.hz <= high)) {
    return "Frequency: 2200 to 2500 or 5150 to 5925 MHz";
  }
  if (!Number.isInteger(slot.attenuation) || slot.attenuation < MIN_ATTENUATION || slot.attenuation > MAX_ATTENUATION) {
    return `Attenuation: ${MIN_ATTENUATION} to ${MAX_ATTENUATION}`;
  }
  return "";
}

export function slotCommand(number, slot) {
  const problem = slotProblem(slot);
  if (problem) {
    throw new Error(problem);
  }
  return `slot ${number} ${slot.hz} ${slot.callsign} ${slot.attenuation}`;
}

export function parseSlots(reply) {
  return [...reply.matchAll(/\| (\d+): (\d+) (\S+) att=(\d+)/g)].map((m) => ({
    hz: Number(m[2]), callsign: m[3], attenuation: Number(m[4]),
  }));
}

export function parsePip(reply) {
  const match = /\bms=(\d+)/.exec(reply);
  return match ? Number(match[1]) : NaN;
}

export function parseStatus(gpsLines, status) {
  const gps = gpsLines.join("\n");
  const field = (text, name) => (new RegExp(`\\b${name}=([-\\d.]+)`).exec(text) || [])[1];
  return {
    connected: field(gps, "connected") === "1",
    airborne: field(gps, "airborne") === "1",
    fix: field(gps, "usable") === "1",
    satellites: Number(field(gps, "sats")),
    crystalPpm: Number((/crystal ([-+\d.]+) ppm/.exec(gps) || [])[1]),
    crystalLive: /crystal [-+\d.]+ ppm(?! \(not valid\))/.test(gps),
    temperature: Number(field(status, "temp")),
    batteryMv: Number(field(status, "battery")),
  };
}

export function cleanLine(text) {
  return text.replace(/\x1b\[[0-9;?]*[A-Za-z]/g, "").replace(/^(\s*rf>\s?)+/, "").trimEnd();
}

// Talks to a Web Serial port. onLine gets every line, onClose is called if the port is lost.
export class Console {
  constructor(port, { onLine = () => {}, onClose = () => {}, timeoutMs = 4000 } = {}) {
    Object.assign(this, { port, onLine, onClose, timeoutMs });
    this.queue = Promise.resolve();
    this.waiting = null;
    this.closing = false;
  }

  async open() {
    await this.port.open({ baudRate: 115200, bufferSize: 8192 });
    // RTS first: RTS alone would hold the chip in reset.
    await this.port.setSignals({ requestToSend: false });
    await this.port.setSignals({ dataTerminalReady: false });
    this.writer = this.port.writable.getWriter();
    this.reader = this.port.readable.getReader();
    this.done = this.readLoop();
  }

  async readLoop() {
    const decoder = new TextDecoder();
    let text = "", error = null;
    try {
      while (true) {
        const { value, done } = await this.reader.read();
        if (done) {
          break;
        }
        const lines = (text + decoder.decode(value, { stream: true })).split(/[\r\n]+/);
        text = lines.pop();
        lines.map(cleanLine).filter(Boolean).forEach((line) => this.handleLine(line));
      }
    } catch (e) {
      error = e;
    }
    this.reader.releaseLock();
    this.waiting?.reject(new Error("The connection was lost"));
    if (!this.closing) {
      this.onClose(error);
    }
  }

  handleLine(line) {
    this.onLine(line);
    const w = this.waiting;
    if (!w) {
      return;
    }
    if (line.startsWith(`OK ${w.reply}`)) {
      w.resolve({ line, lines: [...w.lines, line] });
    } else if (line.startsWith("ERR ")) {
      w.reject(new Error(line.slice(4)));
    } else if (line.startsWith("Unrecognized command")) {
      w.reject(new Error("This firmware does not know the command; flash the tracker firmware"));
    } else {
      w.lines.push(line);
    }
  }

  // One command at a time. reply is the word after OK.
  command(text, reply) {
    const run = async () => {
      let timer;
      try {
        return await new Promise((resolve, reject) => {
          this.waiting = { reply, resolve, reject, lines: [] };
          timer = setTimeout(() => reject(new Error("No answer. Is the tracker firmware on this board?")), this.timeoutMs);
          this.writer.write(new TextEncoder().encode(text + "\r\n")).catch(reject);
        });
      } finally {
        clearTimeout(timer);
        this.waiting = null;
      }
    };
    const result = this.queue.then(run);
    this.queue = result.catch(() => {});
    return result;
  }

  // For typed commands: waits its turn, but not for an answer, which goes to the log.
  send(text) {
    const result = this.queue.then(() => this.writer.write(new TextEncoder().encode(text + "\r\n")));
    this.queue = result.catch(() => {});
    return result;
  }

  async close() {
    this.closing = true;
    await this.reader.cancel().catch(() => {});
    await this.done;
    this.writer.releaseLock();
    await this.port.close().catch(() => {});
  }

  async readSettings() {
    const slots = parseSlots((await this.command("slot", "slots")).line);
    const pip = parsePip((await this.command("pip", "pip")).line);
    if (slots.length !== DEFAULTS.length || Number.isNaN(pip)) {
      throw new Error("The tracker sent settings this page does not understand");
    }
    return { slots, pip };
  }

  // Sends only what changed, then checks what the tracker has stored.
  async writeSettings(wanted, current) {
    wanted.slots.forEach((slot, i) => slotCommand(i + 1, slot)); // all valid before any is sent
    for (const [i, slot] of wanted.slots.entries()) {
      if (JSON.stringify(slot) !== JSON.stringify(current.slots[i])) {
        await this.command(slotCommand(i + 1, slot), "slots");
      }
    }
    if (wanted.pip !== current.pip) {
      await this.command(`pip ${wanted.pip}`, "pip");
    }
    const stored = await this.readSettings();
    if (JSON.stringify(stored) !== JSON.stringify(wanted)) {
      throw new Error("The tracker did not keep all settings; read them again");
    }
    return stored;
  }

  async readStatus() {
    const gps = await this.command("gps", "gps");
    return parseStatus(gps.lines, (await this.command("status", "freq")).line);
  }
}
