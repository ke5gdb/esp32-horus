// A Web Serial port with a tracker behind it, answering like main.c does.
export class FakeTracker {
  constructor({ replies = {} } = {}) {
    this.slots = [[2305100000, "4FSKTEST", 28], [5762000000, "4FSKTEST", 50]];
    this.pip = 100;
    this.commands = [];
    this.replies = replies;
  }
  async open() {
    this.readable = new ReadableStream({ start: (c) => { this.out = c; } });
    let line = "";
    this.writable = new WritableStream({
      write: (chunk) => {
        line += new TextDecoder().decode(chunk);
        while (line.includes("\r\n")) {
          const end = line.indexOf("\r\n");
          this.handle(line.slice(0, end));
          line = line.slice(end + 2);
        }
      },
    });
  }
  async setSignals() {}
  async close() {
    if (this.readable.locked || this.writable.locked) {
      throw new Error("streams are still locked");
    }
  }
  emit(text) {
    const bytes = new TextEncoder().encode(text);
    for (let i = 0; i < bytes.length; i += 7) { // replies arrive in pieces
      this.out.enqueue(bytes.slice(i, i + 7));
    }
  }
  handle(text) {
    this.commands.push(text);
    const [name, ...args] = text.split(" ");
    let reply = this.replies[name];
    if (reply === undefined && name === "slot") {
      if (args.length) {
        this.slots[args[0] - 1] = [Number(args[1]), args[2], Number(args[3])];
      }
      reply = "OK slots" + this.slots.map((s, i) => ` | ${i + 1}: ${s[0]} ${s[1]} att=${s[2]}`).join("");
    } else if (reply === undefined && name === "pip") {
      this.pip = args.length ? Number(args[0]) : this.pip;
      reply = `OK pip ms=${this.pip} sent=12 skipped_hot=0 longest_tune=900 us`;
    } else if (reply === undefined && name === "gps") {
      reply = "module 'test'\r\nPPS pulses 9000, rejected 0, last 0.0 s ago, clock 160 MHz, crystal +1.812 ppm, scatter 9 ns over 17 pulses\r\n" +
        "signals, satellite:dB-Hz (* = used): 3:41* 7:38*\r\n" +
        "OK gps connected=1 airborne=1 fix=3 usable=1 sats=8 time=12:00:00";
    } else if (reply === undefined && name === "status") {
      reply = "OK freq=2305100000 att=80 carrier=0 cal=0x55 fsk=0 temp=54.0 stop=sent late=20 busy=40 battery=7512 mV";
    }
    // Echo, an unrelated line from the packet task, the reply, the next prompt.
    this.emit(`${text}\r\nHORUS sent 4FSKTEST 2305.100 MHz\r\n${reply ?? "Unrecognized command"}\r\n\x1b[0;32mrf>\x1b[0m`);
  }
}
