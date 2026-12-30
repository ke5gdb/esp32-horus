import { Console, DEFAULTS, MAX_ATTENUATION, MIN_ATTENUATION, hzToMhz, mhzToHz, slotProblem } from "./protocol.js";

const $ = (id) => document.getElementById(id);
const FILTERS = [{ usbVendorId: 0x303a }]; // Espressif's built-in USB
const STATUS_INTERVAL_MS = 10000;
let manifest, tracker, current, statusTimer, busy = false;

function log(line) {
  const box = $("log");
  const atEnd = box.scrollTop + box.clientHeight > box.scrollHeight - 30;
  box.append(line + "\n");
  while (box.childNodes.length > 1000) {
    box.firstChild.remove();
  }
  if (atEnd) {
    box.scrollTop = box.scrollHeight;
  }
}

function say(id, text, bad = false) {
  $(id).textContent = text;
  $(id).classList.toggle("bad", bad);
}

function update() {
  const image = manifest?.images[$("image").selectedIndex];
  const usable = "serial" in navigator && !busy;
  $("image-note").textContent = image?.description ?? "";
  $("load-row").hidden = !image?.transmits;
  $("flash").disabled = !usable || !image || (image.transmits && !$("load-ok").checked);
  $("connect").disabled = !usable;
  $("connect").textContent = tracker ? "Disconnect" : "Connect";
  $("settings").hidden = !current;
  for (const id of ["save", "reload", "defaults"]) {
    $(id).disabled = busy;
  }
  $("command").disabled = $("send").disabled = !tracker || busy;
}

async function exclusive(messageId, action) {
  if (busy) {
    return;
  }
  busy = true;
  update();
  try {
    await action();
  } catch (error) {
    if (error.name === "NotFoundError") {
      say(messageId, "No port selected");
    } else {
      say(messageId, error.message || String(error), true);
    }
  } finally {
    busy = false;
    update();
  }
}

// Flashing

async function download(part) {
  const response = await fetch(part.path);
  if (!response.ok) {
    throw new Error(`Could not load ${part.path} (${response.status})`);
  }
  return { address: part.offset, data: new Uint8Array(await response.arrayBuffer()) };
}

async function flash() {
  const image = manifest.images[$("image").selectedIndex];
  const port = tracker?.port ?? await navigator.serial.requestPort({ filters: FILTERS });
  say("flash-message", "Loading the firmware");
  const [{ ESPLoader, Transport }, ...files] =
    await Promise.all([import("./vendor/esptool-js/bundle.js"), ...image.parts.map(download)]);
  await disconnect();

  const transport = new Transport(port);
  const total = files.reduce((sum, file) => sum + file.data.length, 0);
  const before = (index) => files.slice(0, index).reduce((sum, file) => sum + file.data.length, 0);
  let writing = false;
  try {
    say("flash-message", "Connecting to the board");
    const loader = new ESPLoader({
      transport, baudrate: 115200,
      terminal: { clean() {}, writeLine: log, write: (text) => text.trim() && log(text) },
    });
    await loader.main();
    if (loader.chip.CHIP_NAME !== manifest.chip) {
      await loader.after("hard_reset");
      throw new Error(`This is an ${loader.chip.CHIP_NAME}; the firmware is for the ${manifest.chip}. Nothing was changed.`);
    }
    $("progress").hidden = false;
    $("progress").value = 0;
    writing = true;
    say("flash-message", $("erase").checked ? "Erasing, then writing. Keep the board plugged in." : "Writing. Keep the board plugged in.");
    await loader.writeFlash({
      fileArray: files, flashMode: "keep", flashFreq: "keep", flashSize: "keep",
      eraseAll: $("erase").checked, compress: true,
      reportProgress: (index, written) => { $("progress").value = (before(index) + written) / total; },
    });
    await loader.after("hard_reset");
    $("erase").checked = false;
    say("flash-message", `Installed and verified: ${image.name} ${manifest.version}.` +
      (image.transmits ? " It is transmitting now. Connect below to set it up." : ""));
  } catch (error) {
    throw new Error(`${String(error.message || error).replace(/[.\s]*$/, ".")}${writing
      ? " The board may not start until flashing succeeds."
      : ""} To retry, hold BOOT, press and release RST, let go of BOOT, then flash again.`);
  } finally {
    $("progress").hidden = true;
    await transport.disconnect().catch(() => {});
  }
}

// Configuring

DEFAULTS.forEach((slot, i) => {
  const band = $("band").content.cloneNode(true).firstElementChild;
  band.querySelector("legend").textContent = `Slot ${i + 1}`;
  band.querySelector(".usual").textContent = `Usual at ${hzToMhz(slot.hz)} MHz: ${slot.attenuation}.`;
  const attenuation = band.querySelector(".attenuation");
  attenuation.min = MIN_ATTENUATION;
  attenuation.max = MAX_ATTENUATION;
  band.addEventListener("input", checkForm);
  $("bands").append(band);
});

function showSettings({ slots, pip }) {
  [...$("bands").children].forEach((band, i) => {
    const slot = slots[i];
    band.querySelector(".enabled").checked = slot.hz !== 0;
    band.querySelector(".callsign").value = slot.callsign;
    band.querySelector(".mhz").value = hzToMhz(slot.hz || DEFAULTS[i].hz);
    band.querySelector(".attenuation").value = slot.attenuation;
  });
  $("pip").value = pip;
  checkForm();
}

function formSettings() {
  const slots = [...$("bands").children].map((band) => ({
    hz: band.querySelector(".enabled").checked ? mhzToHz(band.querySelector(".mhz").value) : 0,
    callsign: band.querySelector(".callsign").value.trim(),
    attenuation: Number(band.querySelector(".attenuation").value),
  }));
  return { slots, pip: Number($("pip").value) };
}

function checkForm() {
  const { slots, pip } = formSettings();
  [...$("bands").children].forEach((band, i) => {
    const slot = slots[i];
    band.querySelector(".mhz").disabled = !band.querySelector(".enabled").checked;
    band.querySelector(".tone").textContent = slot.hz ? `Lowest tone at ${hzToMhz(slot.hz + 1000)} MHz` : slot.hz === 0 ? "Off" : "";
    const problem = slotProblem(slot);
    for (const name of ["callsign", "mhz", "attenuation"]) {
      const own = { callsign: "Callsign", mhz: "Frequency", attenuation: "Attenuation" }[name];
      band.querySelector(`.${name}`).setCustomValidity(problem.startsWith(own) ? problem : "");
    }
  });
  $("pip").setCustomValidity(pip > 0 && pip < 20 ? "Use 20 to 200, or 0 for none" : "");
}

function lost() {
  clearInterval(statusTimer);
  tracker = current = null;
  say("config-message", "The board was disconnected", true);
  update();
}

async function connect() {
  const port = await navigator.serial.requestPort({ filters: FILTERS });
  const link = new Console(port, { onLine: log, onClose: lost });
  say("config-message", "Connecting");
  try {
    await link.open();
  } catch (error) {
    throw new Error(`Could not open the port. Close other programs that use it. (${error.message})`);
  }
  tracker = link;
  try {
    await new Promise((resolve) => setTimeout(resolve, 300));
    current = await link.readSettings().catch(() => link.readSettings()); // the first may hit leftover input
  } catch (error) {
    await disconnect();
    throw error;
  }
  showSettings(current);
  say("config-message", "Connected. These are the settings stored on the tracker.");
  readStatus();
  statusTimer = setInterval(readStatus, STATUS_INTERVAL_MS);
}

async function disconnect() {
  clearInterval(statusTimer);
  const link = tracker;
  tracker = current = null;
  $("status").replaceChildren();
  await link?.close();
}

async function save() {
  const wanted = formSettings();
  const link = tracker;
  try {
    current = await link.writeSettings(wanted, current);
  } catch (error) {
    // Some may have been stored: compare with the tracker's real settings next time.
    current = await link.readSettings().catch(() => current);
    throw error;
  }
  say("config-message", "Saved on the tracker. Used from the next packet.");
}

async function readStatus() {
  const link = tracker;
  if (!link) {
    return;
  }
  try {
    const s = await link.readStatus();
    if (link !== tracker) {
      return;
    }
    const items = {
      GPS: !s.connected ? "Not connected" : s.fix ? "3D fix" : "Searching",
      Satellites: s.satellites,
      "High altitude mode": s.airborne ? "Confirmed" : "Not confirmed",
      "Crystal error": `${s.crystalPpm.toFixed(3)} ppm${s.crystalLive ? "" : ", not live"}`,
      "Chip temperature": `${s.temperature.toFixed(0)} °C`,
      Battery: `${(s.batteryMv / 1000).toFixed(2)} V`,
    };
    $("status").replaceChildren(...Object.entries(items).map(([name, value]) => {
      const box = document.createElement("div"), dt = document.createElement("dt"), dd = document.createElement("dd");
      dt.textContent = name;
      dd.textContent = value;
      box.append(dt, dd);
      return box;
    }));
  } catch (error) {
    log(`Status: ${error.message}`);
  }
}

$("image").addEventListener("change", update);
$("load-ok").addEventListener("change", update);
$("pip").addEventListener("input", checkForm);
$("flash").addEventListener("click", () => exclusive("flash-message", flash));
$("connect").addEventListener("click", () => exclusive("config-message", async () => {
  if (tracker) {
    await disconnect();
    say("config-message", "Disconnected");
  } else {
    await connect();
  }
}));
$("settings").addEventListener("submit", (event) => {
  event.preventDefault();
  exclusive("config-message", save);
});
$("reload").addEventListener("click", () => exclusive("config-message", async () => {
  current = await tracker.readSettings();
  showSettings(current);
  say("config-message", "These are the settings stored on the tracker.");
}));
$("defaults").addEventListener("click", () => {
  showSettings({ slots: DEFAULTS, pip: 100 });
  say("config-message", "Defaults filled in, not saved yet.");
});
$("console").addEventListener("submit", (event) => {
  event.preventDefault();
  const text = $("command").value.trim();
  if (text && tracker) {
    log(`> ${text}`);
    $("command").value = "";
    tracker.send(text).catch((error) => log(error.message));
  }
});
window.addEventListener("beforeunload", (event) => {
  if (busy) {
    event.preventDefault();
  }
});

$("unsupported").hidden = "serial" in navigator;
update();
try {
  const response = await fetch("manifest.json", { cache: "no-cache" });
  if (!response.ok) {
    throw new Error(response.status);
  }
  manifest = await response.json();
  $("version").textContent = `Build ${manifest.version}.`;
  $("image").append(...manifest.images.map((image) => new Option(image.name)));
  if (manifest.source) {
    $("source").href = manifest.source;
    $("source").hidden = false;
  }
} catch {
  say("flash-message", "No firmware with this copy of the page. Configuring still works.");
}
update();
