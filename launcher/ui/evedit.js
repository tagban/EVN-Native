// evedit.net in the launcher's window (site/design/spec.md, "Submitting a plug-in"): waiting
// plug-ins beside the others when "Review plug-ins not yet published" is on, each one's page (try
// it, vote), the Archive, the launcher's key, and the owner's tools. Every request goes through
// the one `evedit` command (evedit.rs), which signs it with the launcher's key.
//
// It sits on main.js: renderPlay() also draws the waiting plug-ins, and show("play") keeps a side
// screen up while one is open (main.js refreshes on focus, e.g. after a file dialog).

const ev = (cmd, args = {}) => invoke("evedit", { cmd, args });

let away = null; // the side screen open, if any
let me = null; // GET /v1/submissions: {nickname, owner, submissions}
let waiting = null; // GET /v1/pending, with what's here
let waitingAt = 0;
let keyInfo = null;

const baseShow = show;
show = function (id) {
  baseShow(id === "play" && away ? away : id);
};
const baseRenderPlay = renderPlay;
renderPlay = function () {
  baseRenderPlay();
  $("open-key").hidden = false;
  drawWaiting();
};

function open(id) {
  away = id;
  baseShow(id);
  document.querySelector("main.panel").scrollTop = 0;
}

function back() {
  away = null;
  refresh();
}

for (const b of document.querySelectorAll(".side .back")) b.onclick = back;

// --- a little DOM ---------------------------------------------------------------------------------

function h(tag, props, ...kids) {
  const e = document.createElement(tag);
  for (const [k, v] of Object.entries(props || {})) {
    if (v === null || v === undefined || v === false) continue;
    if (k === "class") e.className = v;
    else if (k === "text") e.textContent = v;
    else if (k.startsWith("on")) e[k] = v;
    else e.setAttribute(k, v === true ? "" : v);
  }
  for (const c of kids.flat(Infinity)) {
    if (c === null || c === undefined || c === false) continue;
    add(e, c instanceof Node ? c : String(c));
  }
  return e;
}

const KB = (b) => (b >= 1048576 ? `${(b / 1048576).toFixed(1)} MB` : `${Math.max(1, Math.round(b / 1024))} KB`);
const when = (t) => (t ? new Date(t * 1000).toLocaleString() : "");
const thumbs = (v) => (v ? `👍 ${v.up} of ${v.needed}` + (v.down ? ` · 👎 ${v.down}` : "") : "");
const checksText = (c) =>
  !c ? "" : [c.kind === "ours" ? "an EVN-Native file" : c.kind, c.files && `${c.files} files`, c.rez && `${c.rez} .rez`, c.forks && `${c.forks} Mac forks`, c.game && `for ${c.game}`].filter(Boolean).join(", ");
const byType = (m) =>
  Object.entries(m || {})
    .map(([t, n]) => `${n} ${t}`)
    .join(", ");

// A button that runs fn, shows it's busy, and puts any refusal in `say` (an element).
function act(label, fn, opts = {}) {
  const b = h("button", { class: "pill small" + (opts.grey ? " grey" : ""), text: label });
  b.onclick = async () => {
    if (opts.confirm && !(await sure(opts.confirm))) return;
    const say = typeof opts.say === "function" ? opts.say() : opts.say;
    if (say) {
      say.textContent = "";
      say.hidden = true;
    }
    b.disabled = true;
    const was = b.textContent;
    b.textContent = opts.busy || "…";
    try {
      await fn(b);
    } catch (err) {
      const text = err && err.message ? err.message : String(err);
      if (say) {
        say.textContent = text;
        say.hidden = false;
      } else tell(text);
    } finally {
      b.disabled = false;
      b.textContent = was;
    }
  };
  return b;
}

// append(), leaving out what's null or false (the DOM's own would write "null")
function add(el, ...kids) {
  for (const c of kids.flat(Infinity)) if (c !== null && c !== undefined && c !== false) el.append(c instanceof Node ? c : String(c));
}

const sayLine = () => h("p", { class: "error", hidden: true });

// the dialog plugin's own message and question boxes (the webview's alert and confirm may not show)
const tell = (text) => (dialog && dialog.message ? dialog.message(text, { title: "EV Nova" }) : alert(text));
const sure = async (text) => (dialog && dialog.ask ? dialog.ask(text, { title: "EV Nova", kind: "warning" }) : confirm(text));

// --- who the launcher is --------------------------------------------------------------------------

async function whoami() {
  try {
    me = await ev("whoami");
  } catch (err) {
    me = null;
  }
  $("open-owner").hidden = !(me && me.owner);
  return me;
}

// --- waiting plug-ins, on the plug-ins screen -----------------------------------------------------

async function loadWaiting(force) {
  if (!force && waiting && Date.now() - waitingAt < 30000) return waiting;
  try {
    waiting = await ev("pending");
    waiting.error = null;
  } catch (err) {
    waiting = { items: [], error: String(err) };
  }
  waitingAt = Date.now();
  return waiting;
}

async function drawWaiting(force) {
  const box = $("review-on");
  if (!keyInfo) {
    try {
      keyInfo = await ev("key_info");
    } catch (err) {
      keyInfo = { review: false };
    }
  }
  box.checked = !!keyInfo.review;
  const pl = $("plugins");
  for (const old of pl.querySelectorAll(".waiting-part")) old.remove();
  if (!keyInfo.review) return;
  const w = await loadWaiting(force);
  for (const old of pl.querySelectorAll(".waiting-part")) old.remove();
  // a waiting plug-in being tried is a file in the Plugins folder too: say so beside it
  const tried = {};
  for (const it of w.items || []) if (it.local && it.local.tried) tried[it.local.tried.file] = it;
  for (const row of pl.querySelectorAll("label.plugin")) {
    const name = row.querySelector("span")?.textContent;
    if (tried[name] && !row.querySelector(".tag")) add(row, h("span", { class: "tag", text: "waiting" }));
  }
  pl.querySelector(".empty")?.remove();
  add(pl, h("div", { class: "waiting-head waiting-part" },
    h("span", { text: "Waiting for votes" }),
    me && me.owner ? h("button", { class: "link", text: "Owner's queue ›", onclick: () => openOwner("queue") }) : null));
  if (w.error) add(pl, h("div", { class: "empty waiting-part error", text: w.error }));
  else if (!w.items.length) add(pl, h("div", { class: "empty waiting-part", text: "Nothing is waiting for votes." }));
  for (const it of w.items || []) {
    const row = h(
      "div",
      { class: "plugin waiting waiting-part", role: "button", tabindex: "0", title: it.description || "" },
      h("span", { class: "tag" + (it.status === "held" ? " held" : ""), text: it.status === "held" ? "held" : "waiting" }),
      h("span", { class: "name", text: it.name }),
      h("span", { class: "thumbs", text: thumbs(it.votes) }),
      it.yours ? h("span", { class: "tag yours", text: "yours" }) : null,
      it.mine ? h("span", { class: "tag mine", text: it.mine.up ? "you: 👍" : "you: 👎" }) : null,
      it.local && it.local.tried ? h("span", { class: "tag", text: "trying" }) : null,
      h("span", { class: "go", text: it.yours ? "Look ›" : it.mine ? "Change vote ›" : "Review ›" })
    );
    row.onclick = () => openReview(it.id);
    row.onkeydown = (e) => {
      if (e.key === "Enter" || e.key === " ") openReview(it.id);
    };
    add(pl, row);
  }
  for (const t of w.gone || []) {
    const say = sayLine();
    add(pl, h("div", { class: "plugin waiting waiting-part" },
      h("span", { class: "tag mine", text: "not waiting" }),
      h("span", { class: "dim small", text: `"${t.file}" isn't waiting any more: published, rejected or taken back.` }),
      act("Take it out", async () => {
        await ev("pending_try", { id: t.id, on: false });
        waitingAt = 0;
        await refresh();
      }, { grey: true, say }), say));
  }
}

$("review-on").onchange = async () => {
  const on = $("review-on").checked;
  try {
    await ev("set_review", { on });
    keyInfo = { ...(keyInfo || {}), review: on };
    drawWaiting(true);
  } catch (err) {
    $("review-on").checked = !on;
    setError("play-error", String(err));
  }
};

// --- one waiting plug-in: look, try, vote ---------------------------------------------------------

function reportPart(f) {
  if (!f) return null;
  if (f.error) return h("p", { class: "error", text: f.error });
  const r = f.report;
  if (!r) return null;
  const how = r.from === "evn" ? "It's an EVN-Native file already." : `Made into an .evn from ${r.from === "rez" ? "Windows .rez files" : r.from === "media" ? "movies and music" : "Mac resource forks"}${r.via.length ? ` (it came as ${r.via.join(", ")})` : ""}.`;
  const ch = r.changes;
  return h(
    "div",
    { class: "report" },
    h("p", { text: how }),
    h("dl", {},
      h("dt", { text: "Files" }), h("dd", { text: r.files.join(", ") || "none" }),
      h("dt", { text: "Resources" }), h("dd", { text: r.total ? `${r.total}: ${byType(r.resources)}` : "none" }),
      ch ? [h("dt", { text: "Adds" }), h("dd", { text: byType(ch.added) || "nothing new" })] : null,
      ch ? [h("dt", { text: "Replaces" }), h("dd", { text: byType(ch.replaced) || "none of the game's own" })] : null,
      !ch ? [h("dt", { text: "Changes" }), h("dd", { text: "The game's own Nova Files weren't found to compare with." })] : null,
      h("dt", { text: "Overlaps" }),
      h("dd", {},
        r.overlaps.length
          ? h("ul", { class: "plain" }, r.overlaps.map((o) =>
              h("li", {}, h("b", { text: o.plugin }), o.on ? " (chosen)" : "", `: ${o.count} of the same resources, such as `,
                Object.entries(o.types).map(([t, ids]) => `${t} ${ids.join(", ")}`).join("; "))))
          : "none of the other plug-ins here")
    ),
    r.notes.length ? h("details", {}, h("summary", { text: `${r.notes.length} note${r.notes.length > 1 ? "s" : ""} from converting it` }), h("ul", { class: "plain" }, r.notes.map((n) => h("li", { text: n })))) : null
  );
}

async function openReview(id) {
  open("review");
  const body = $("rv-body");
  body.textContent = "";
  $("rv-title").textContent = "";
  const w = await loadWaiting(true);
  const it = (w.items || []).find((x) => x.id === id);
  if (!it) {
    $("rv-title").textContent = "Not waiting any more";
    add(body, h("p", { text: "It's been published, held or taken back since. Back to the plug-ins to see what's waiting." }));
    return;
  }
  let local = null;
  if (it.local && it.local.fetched) {
    try {
      local = await ev("pending_report", { id });
    } catch (err) {}
  }
  $("rv-title").textContent = it.name;
  const say = sayLine();
  const meta = [it.version && `version ${it.version}`, it.game, it.category, it.by && `by ${it.by}`, it.nickname && `sent in by ${it.nickname}`].filter(Boolean).join(" · ");
  const checks = checksText(it.checks);

  // try it
  const tryBox = h("section", { class: "box" }, h("h2", { text: "Try it" }));
  if (!local) {
    add(tryBox, 
      h("p", { text: `Download ${it.file.name} (${KB(it.file.size)}). The launcher makes it into a plug-in the game loads, and shows what it changes.` }),
      h("div", { class: "buttons left" },
        act("Download and look", async () => {
          await ev("pending_fetch", { submission: it });
          await openReview(id);
        }, { busy: "Downloading…", say }))
    );
  } else {
    const trying = !!(it.local && it.local.tried);
    add(tryBox, 
      reportPart(local),
      h("div", { class: "buttons left" },
        local.evn
          ? act(trying ? "Take it out of my plug-ins" : "Add it to my plug-ins", async () => {
              await ev("pending_try", { id, on: !trying });
              await openReview(id);
            }, { say, grey: trying })
          : null,
        trying
          ? act("Play", async () => {
              away = null;
              await refresh();
              $("play-go").click();
            }, { say })
          : null,
        act("Download again", async () => {
          await ev("pending_fetch", { submission: it });
          await openReview(id);
        }, { grey: true, busy: "Downloading…", say }),
        act("Forget it", async () => {
          await ev("pending_forget", { id });
          await openReview(id);
        }, { grey: true, say, confirm: "Take it out of your plug-ins and delete the download?" })
      ),
      trying ? h("p", { class: "hint-line", text: `It's in ${it.local.tried.edition}'s plug-ins as "${it.local.tried.file}", chosen.` }) : null
    );
  }

  // vote
  const voteBox = h("section", { class: "box" }, h("h2", { text: "Your vote" }));
  const sayVote = sayLine();
  if (it.yours) {
    add(voteBox, h("p", { text: "This is yours: players vote on it, and you can't. You see its thumbs and notes on evedit.net's submit page too." }));
  } else if (w.votes_from) {
    add(voteBox, h("p", { text: `This launcher's key is new. It can vote from ${when(w.votes_from)}: a key votes once it's a day old.` }));
  } else if (!it.fetched) {
    add(voteBox, h("p", { text: "Download it and try it first, then vote." }));
  } else {
    if (it.mine) add(voteBox, h("p", { class: "mine-line", text: it.mine.up ? "You gave it a thumbs up. You can change it." : `You gave it a thumbs down: "${it.mine.note}". You can change it.` }));
    const note = h("textarea", { rows: "3", maxlength: "500", placeholder: "What's wrong with it, for the author (needed for a thumbs down)" });
    if (it.mine && !it.mine.up) note.value = it.mine.note || "";
    const result = h("p", { class: "ok", hidden: true });
    const done = async (r) => {
      result.hidden = false;
      result.textContent =
        r.status === "published" ? "That was the vote it needed: it's published, and in the Archive within minutes." : r.status === "held" ? `Sent. ${thumbs(r.votes)}: two thumbs down hold it for the owner.` : `Sent. ${thumbs(r.votes)}.`;
      waitingAt = 0;
      if (r.status !== "published") setTimeout(() => openReview(id), 900);
    };
    add(voteBox, 
      h("div", { class: "buttons left" },
        act("👍 Thumbs up", async () => done(await ev("vote", { id, up: true })), { say: sayVote }),
        act("👎 Thumbs down", async () => {
          if (!note.value.trim()) {
            note.focus();
            throw new Error("Say what's wrong, for the author.");
          }
          await done(await ev("vote", { id, up: false, note: note.value }));
        }, { say: sayVote, grey: true })
      ),
      note,
      sayVote,
      result
    );
  }

  // the owner publishes or rejects it here too, seeing every vote and note
  let ownerBox = null;
  if (me && me.owner) {
    ownerBox = h("section", { class: "box" }, h("h2", { text: "Owner" }));
    try {
      const q = await ownerCall("GET", "/v1/owner/queue");
      const qit = q.items.find((x) => x.id === id);
      add(ownerBox, qit
        ? queueCard(qit, async () => {
            waitingAt = 0;
            back();
          }, false)
        : h("p", { class: "meta", text: "It isn't in the owner's queue any more." }));
    } catch (err) {
      add(ownerBox, h("p", { class: "error", text: String(err) }));
    }
  }

  add(body, 
    h("div", { class: "rv-top" },
      h("span", { class: "tag" + (it.status === "held" ? " held" : ""), text: it.status === "held" ? "held for the owner" : "waiting for votes" }),
      it.yours ? h("span", { class: "tag yours", text: "yours" }) : null,
      h("span", { class: "big-thumbs", text: thumbs(it.votes) })),
    h("p", { class: "meta", text: meta }),
    it.description ? h("p", { class: "desc", text: it.description }) : null,
    it.credits && it.credits.length
      ? h("div", {}, h("h2", { text: "Credits" }), h("ul", { class: "plain" }, it.credits.map((c) => h("li", { text: [c.what, c.from && `from ${c.from}`, c.by && `by ${c.by}`].filter(Boolean).join(" ") }))))
      : null,
    checks ? h("p", { class: "meta", text: `Checked by evedit.net: ${checks}. No programs.` }) : null,
    it.notes && it.notes.length ? h("div", {}, h("h2", { text: "Thumbs-down notes" }), h("ul", { class: "plain" }, it.notes.map((n) => h("li", { text: n })))) : null,
    tryBox,
    voteBox,
    ownerBox
  );
  add(tryBox, say);
}

// --- the Archive ------------------------------------------------------------------------------------

let archive = null;

function arDone(text) {
  $("ar-done").textContent = text || "";
  $("ar-done").hidden = !text;
}

async function openArchive(again) {
  open("archive");
  arDone("");
  const list = $("ar-list");
  // each item says which edition it goes into, so the list is asked again after a change of edition
  if (!archive || again || (state && archive.current !== state.edition)) {
    list.textContent = "";
    add(list, h("div", { class: "empty", text: "Fetching the archive's list…" }));
    try {
      archive = await ev("archive", { refresh: !!again });
    } catch (err) {
      archive = { items: [], notes: [String(err)], current: state && state.edition };
    }
    const cats = [...new Set(archive.items.map((i) => i.category).filter(Boolean))].sort();
    const sel = $("ar-category");
    const was = sel.value;
    sel.textContent = "";
    add(sel, h("option", { value: "", text: "Every category" }), cats.map((c) => h("option", { value: c, text: c })));
    sel.value = cats.includes(was) ? was : "";
  }
  const theirs = [...new Set(archive.items.map((i) => i.edition))];
  $("ar-about").textContent =
    archive.items.length && !theirs.includes(archive.current)
      ? `From evedit.net's archive. These are ${theirs.join(" and ")} plug-ins, and you're playing ${archive.current}: installing one puts it in ${theirs.length > 1 ? "its edition's" : theirs[0] + "'s"} plug-ins.`
      : "From evedit.net's archive. Installing one puts it in your plug-ins, chosen.";
  $("ar-notes").hidden = !archive.notes.length;
  $("ar-notes").textContent = archive.notes.join(" ");
  drawArchive();
}

function drawArchive() {
  const list = $("ar-list");
  list.textContent = "";
  const q = $("ar-search").value.trim().toLowerCase();
  const cat = $("ar-category").value;
  const here = (i) => (i.edition === archive.current ? 0 : 1);
  const items = archive.items.filter(
    (i) => (!cat || i.category === cat) && (!q || `${i.name} ${i.author || ""} ${i.description || ""} ${(i.submitted && i.submitted.nickname) || ""}`.toLowerCase().includes(q))
  );
  items.sort((a, b) => here(a) - here(b));
  if (!items.length) add(list, h("div", { class: "empty", text: archive.items.length ? "Nothing matches." : "The archive's list isn't here yet." }));
  const say = sayLine();
  add(list, say);
  for (const it of items.slice(0, 400)) {
    const inst = it.installed;
    const elsewhere = it.edition !== archive.current;
    // the Play screen's plug-ins list is drawn again behind this one, so it's there on going back
    const after = async (text) => {
      archive = await ev("archive", {});
      drawArchive();
      arDone(text);
      refresh().catch(() => {});
    };
    const btn = inst && inst.current
      ? act("Remove", async () => {
          await ev("archive_remove", { id: it.id });
          await after(`"${it.name}" is out of ${inst.edition}'s plug-ins.`);
        }, { grey: true, say })
      : act(inst ? "Update" : elsewhere ? `Install for ${it.edition}` : "Install", async () => {
          const r = await ev("archive_install", { id: it.id });
          await after(`"${it.name}" is in ${r.edition}'s plug-ins as "${r.file}", chosen.` + (r.converted ? " It was made into an .evn first." : ""));
        }, { busy: "Installing…", say });
    add(list, 
      h("div", { class: "ar-item", title: it.description || "" },
        h("div", { class: "ar-main" },
          h("div", {},
            h("b", { text: it.name }),
            it.version ? h("span", { class: "dim", text: ` ${it.version}` }) : null,
            it.added ? h("span", { class: "tag new", text: "New" }) : null,
            inst ? h("span", { class: "tag", text: inst.current ? "installed" : "update" }) : null),
          h("div", { class: "dim small", text: [it.category, elsewhere && `for ${it.edition}`, it.author && `by ${it.author}`, it.added && it.submitted && `sent in by ${it.submitted.nickname}`, KB(it.size || 0)].filter(Boolean).join(" · ") })),
        btn)
    );
  }
  if (items.length > 400) add(list, h("div", { class: "empty", text: `And ${items.length - 400} more: search to narrow it down.` }));
}

$("ar-search").oninput = () => archive && drawArchive();
$("ar-category").onchange = () => archive && drawArchive();
$("ar-refresh").onclick = () => openArchive(true);
$("find-plugins").onclick = () => openArchive(false);

// --- the key ----------------------------------------------------------------------------------------

function copyable(text) {
  const code = h("code", { class: "path copy", text });
  const b = h("button", { class: "pill small grey", text: "Copy" });
  b.onclick = async () => {
    try {
      await navigator.clipboard.writeText(text);
      b.textContent = "Copied";
    } catch (err) {
      const r = document.createRange();
      r.selectNodeContents(code);
      getSelection().removeAllRanges();
      getSelection().addRange(r);
      b.textContent = "Selected: ⌘C";
    }
    setTimeout(() => (b.textContent = "Copy"), 1500);
  };
  return h("div", { class: "row" }, code, b);
}

async function openKey() {
  open("key");
  const body = $("key-body");
  body.textContent = "";
  const say = sayLine();
  try {
    keyInfo = await ev("key_info");
  } catch (err) {
    add(body, h("p", { class: "error", text: String(err) }));
    return;
  }
  await whoami();
  const nick = (me && me.nickname) || keyInfo.nickname;
  const k = keyInfo.public;
  const pickFile = async (title) => dialog.open({ title, multiple: false, directory: false, filters: [{ name: "evedit.net key", extensions: ["json"] }] });
  add(body, 
    h("p", { text: "The launcher signs what it sends to evedit.net with a key of its own: votes on waiting plug-ins, and the owner's tools. Its private half stays on this computer." }),
    h("h2", { text: "Public key" }),
    copyable(k),
    h("p", { class: "meta", text: nick ? `It sends as ${nick}${me && me.owner ? ", the owner" : ""}.` : "It has no nickname yet: a key gets one when it sends a plug-in, or when the owner grants it one." }),
    me === null ? h("p", { class: "error", text: "evedit.net's service didn't answer, so the nickname may be out of date." }) : null,
    h("h2", { text: "For the owner" }),
    h("p", { text: "To make this launcher the owner's, put this line in site/api/wrangler.toml, under [vars], and deploy. That key always carries the nickname Tagban; link any others below." }),
    copyable(`OWNER_KEY = "${k}"`),
    h("h2", { text: "Other keys" }),
    h("p", { text: "The site's submit page and EV Edit save keys as evedit-key.json. Link one to this launcher's, and both send as one nickname. Or use a saved key here instead of this one (this one is kept beside it)." }),
    say,
    h("div", { class: "buttons left" },
      act("Link a saved key…", async () => {
        const p = await pickFile("Choose the evedit-key.json to link");
        if (!p) return;
        const r = await ev("key_link", { path: p });
        await tell(`Linked: both keys send as ${r.nickname}.`);
        await openKey();
      }, { say }),
      act("Use a saved key…", async () => {
        const p = await pickFile("Choose the evedit-key.json to use");
        if (!p) return;
        if (!(await sure("Use that key instead of this launcher's? This launcher's key is kept in a file beside it."))) return;
        await ev("key_use", { path: p });
        waiting = null;
        await openKey();
      }, { grey: true, say }),
      act("Save this key…", async () => {
        const p = await dialog.save({ title: "Save this launcher's key", defaultPath: "evedit-key.json", filters: [{ name: "evedit.net key", extensions: ["json"] }] });
        if (!p) return;
        await ev("key_save", { path: p });
        await tell("Saved. Keep it private: anyone with that file can send plug-ins and vote as you.");
      }, { grey: true, say })),
    h("p", { class: "meta", text: `Kept in ${keyInfo.file}. Service: ${keyInfo.api}.` })
  );
}

$("open-key").onclick = openKey;

// --- the owner's tools --------------------------------------------------------------------------------

const ownerCall = (method, path, body) => ev("call", { method, path, body: body || null });
let owTab = "queue";

function owError(text) {
  $("ow-error").textContent = text || "";
  $("ow-error").hidden = !text;
}

async function openOwner(tab) {
  open("owner");
  owTab = tab || owTab;
  for (const b of $("ow-tabs").querySelectorAll("button")) b.classList.toggle("on", b.dataset.tab === owTab);
  owError("");
  const body = $("ow-body");
  body.textContent = "";
  add(body, h("div", { class: "empty", text: "Asking evedit.net…" }));
  try {
    const part = await OWNER[owTab]();
    body.textContent = "";
    add(body, part);
  } catch (err) {
    body.textContent = "";
    owError(String(err));
  }
}

for (const b of $("ow-tabs").querySelectorAll("button")) b.onclick = () => openOwner(b.dataset.tab);
$("open-owner").onclick = () => openOwner();

const field = (label, input) => h("label", { class: "field" }, h("span", { text: label }), input);
const input = (props) => h("input", { type: "text", ...props });

// One waiting or held plug-in as the owner sees it: every vote and note, publish (with what to
// change) or reject with a note. `after` runs once it's done.
function queueCard(it, after, look = true) {
  const say = sayLine();
  const local = h("div", {});
  const pub = h("div", { class: "form", hidden: true });
  const rej = h("div", { class: "form", hidden: true });
  const f = {
    name: input({ value: it.name }),
    version: input({ value: it.version || "" }),
    category: h("select", {}, ["Plugins", "Cheats", "Guides", "Misc"].map((c) => h("option", { value: c, text: c, selected: c === it.category }))),
    id: input({ value: it.updates || "", placeholder: "an archive id, or empty for a new item" }),
    status: h("select", {}, h("option", { value: "converted", text: "converted (published by the owner)" }), h("option", { value: "tested", text: "tested (players played it)" })),
    note: h("textarea", { rows: "2", placeholder: "A note for the author (optional)" }),
  };
  add(pub, 
    field("Name", f.name), field("Version", f.version), field("Category", f.category), field("As a new version of", f.id), field("Status", f.status), field("Note", f.note),
    h("div", { class: "buttons left" }, act("Publish it", async () => {
      const item = {};
      if (f.name.value !== it.name) item.name = f.name.value;
      if (f.version.value !== (it.version || "")) item.version = f.version.value;
      if (f.category.value !== it.category) item.category = f.category.value;
      if (f.id.value.trim()) item.id = f.id.value.trim();
      const r = await ownerCall("POST", `/v1/owner/submissions/${it.id}/publish`, { item, status: f.status.value, note: f.note.value });
      await tell(`Published as ${r.item.id}.`);
      await after();
    }, { say }))
  );
  const why = h("textarea", { rows: "2", placeholder: "Why, for the author (needed)" });
  add(rej, field("Note", why), h("div", { class: "buttons left" }, act("Reject it", async () => {
    if (!why.value.trim()) throw new Error("Say why, for the author.");
    await ownerCall("POST", `/v1/owner/submissions/${it.id}/reject`, { note: why.value });
    await after();
  }, { say, grey: true })));
  return h("div", { class: "card" },
      h("div", { class: "rv-top" }, h("b", { text: it.name }), it.version ? h("span", { class: "dim", text: it.version }) : null,
        h("span", { class: "tag" + (it.status === "held" ? " held" : ""), text: it.status }), h("span", { class: "big-thumbs", text: thumbs(it.votes) })),
      h("p", { class: "meta", text: [it.game, it.category, it.by && `by ${it.by}`, `sent in by ${it.nickname}`, `${it.file.name}, ${KB(it.file.size)}`, it.updates && `says it updates ${it.updates}`].filter(Boolean).join(" · ") }),
      it.description ? h("p", { class: "desc", text: it.description }) : null,
      it.credits && it.credits.length ? h("p", { class: "meta", text: "Credits: " + it.credits.map((c) => [c.what, c.from && `from ${c.from}`, c.by && `by ${c.by}`].filter(Boolean).join(" ")).join("; ") }) : null,
      it.checks ? h("p", { class: "meta", text: `Checked by evedit.net: ${checksText(it.checks)}. No programs.` }) : null,
      h("p", { class: "meta mono", text: `SHA-256 ${it.sha256}` }),
      it.all_votes.length
        ? h("table", { class: "votes" }, it.all_votes.map((v) => h("tr", {}, h("td", { class: "mono", text: v.key }), h("td", { text: v.up ? "👍" : "👎" }), h("td", { text: v.note || "" }), h("td", { class: "dim", text: when(v.at) }))))
        : h("p", { class: "meta", text: "No votes yet." }),
      say,
      h("div", { class: "buttons left" },
        look
          ? act("Download and look", async () => {
              const r = await ev("pending_fetch", { submission: it });
              local.textContent = "";
              add(local, reportPart(r));
            }, { grey: true, busy: "Downloading…", say })
          : null,
        act("Publish…", async () => {
          pub.hidden = !pub.hidden;
          rej.hidden = true;
        }),
        act("Reject…", async () => {
          rej.hidden = !rej.hidden;
          pub.hidden = true;
        }, { grey: true })),
      local, pub, rej);
}

const OWNER = {
  async queue() {
    const q = await ownerCall("GET", "/v1/owner/queue");
    const out = h("div", { class: "cards" });
    if (!q.items.length) add(out, h("div", { class: "empty", text: "Nothing is waiting or held." }));
    for (const it of q.items) add(out, queueCard(it, () => openOwner("queue")));
    return out;
  },

  async items() {
    const out = h("div", {});
    const ar = await ev("archive", {});
    const added = ar.items.filter((i) => i.added);
    // pulled items leave added.json: the log names them
    let pulled = [];
    try {
      const lg = await ownerCall("GET", "/v1/owner/log");
      pulled = [...new Set(lg.log.filter((l) => l.what === "pulled").map((l) => l.detail))].filter((id) => !added.some((a) => a.id === id));
    } catch (err) {}
    const look = input({ placeholder: "an item's id, e.g. red-cube or 1891" });
    const detail = h("div", {});
    const say = sayLine();
    const show1 = async (id) => {
      look.value = id;
      detail.textContent = "";
      const it = await ownerCall("GET", `/v1/owner/items/${encodeURIComponent(id)}`);
      const give = input({ placeholder: "nickname" });
      const say2 = sayLine();
      add(detail, 
        h("div", { class: "card" },
          h("div", { class: "rv-top" }, h("b", { text: it.id }), it.pulled ? h("span", { class: "tag held", text: "pulled" }) : it.current ? h("span", { class: "tag", text: "published" }) : h("span", { class: "tag", text: "in the release" })),
          h("p", { class: "meta", text: `Whose: ${it.owner || "nobody's yet"}. Current version: ${it.current ?? "none from submissions"}.` }),
          it.versions.length
            ? h("table", { class: "votes" }, h("tr", {}, h("th", { text: "seq" }), h("th", { text: "version" }), h("th", { text: "file" }), h("th", { text: "status" }), h("th", {})),
                it.versions.map((v) => h("tr", {}, h("td", { text: v.seq }), h("td", { text: v.version }), h("td", { text: v.file }), h("td", { text: v.status }),
                  h("td", {}, v.seq === it.current && !it.pulled ? h("span", { class: "dim", text: "current" }) : act("Put this one back", async () => {
                    await ownerCall("POST", `/v1/owner/items/${encodeURIComponent(it.id)}/restore`, { seq: v.seq });
                    await show1(it.id);
                  }, { say: say2, grey: true, confirm: `Make version ${v.seq} (${v.file}) the current one?` })))))
            : null,
          say2,
          h("div", { class: "buttons left" },
            it.current !== null && !it.pulled ? act("Pull it", async () => {
              await ownerCall("POST", `/v1/owner/items/${encodeURIComponent(it.id)}/pull`, {});
              await show1(it.id);
            }, { say: say2, confirm: `Take ${it.id} out of the archive? Its files stay, for the record.` }) : null,
            it.pulled ? act("Put it back", async () => {
              await ownerCall("POST", `/v1/owner/items/${encodeURIComponent(it.id)}/restore`, {});
              await show1(it.id);
            }, { say: say2 }) : null),
          h("div", { class: "row" }, field("Give it to", give), act("Give", async () => {
            const r = await ownerCall("POST", `/v1/owner/items/${encodeURIComponent(it.id)}/owner`, { nickname: give.value });
            await tell(`${r.item} is ${r.nickname}'s now.`);
            await show1(it.id);
          }, { say: say2, grey: true })))
      );
    };
    add(out, 
      h("div", { class: "row" }, field("Look up", look), act("Look", () => show1(look.value.trim()), { say, grey: true })),
      say,
      detail,
      h("h2", { text: "Published from submissions" }),
      added.length || pulled.length
        ? h("div", { class: "list" },
            added.map((i) => h("div", { class: "plugin", role: "button", onclick: () => show1(i.id).catch((e) => owError(String(e))) },
              h("b", { text: i.name }), h("span", { class: "dim", text: `${i.id} · sent in by ${i.submitted ? i.submitted.nickname : "?"}` }))),
            pulled.map((id) => h("div", { class: "plugin", role: "button", onclick: () => show1(id).catch((e) => owError(String(e))) },
              h("b", { text: id }), h("span", { class: "tag held", text: "pulled" }))))
        : h("p", { class: "meta", text: "None yet." })
    );
    return out;
  },

  async requests() {
    const kr = await ownerCall("GET", "/v1/owner/key-requests");
    const out = h("div", { class: "cards" });
    if (!kr.requests.length) add(out, h("div", { class: "empty", text: "No key requests." }));
    for (const q of kr.requests) {
      const say = sayLine();
      const nick = input({ value: q.nickname });
      const items = input({ value: q.items.join(", "), placeholder: "archive ids, with commas" });
      const note = h("textarea", { rows: "2", placeholder: "A note for them (optional)" });
      const open1 = q.status === "open";
      add(out, 
        h("div", { class: "card" },
          h("div", { class: "rv-top" }, h("b", { text: q.nickname }), h("span", { class: "tag" + (open1 ? "" : " held"), text: q.status }), h("span", { class: "dim", text: q.kind === "lost" ? "lost key" : q.kind === "claim" ? "claiming plug-ins" : "other" })),
          q.email ? h("p", {}, h("span", { class: "label", text: "E-mail (private) " }), h("span", { class: "path", text: q.email })) : null,
          q.items.length ? h("p", { class: "meta", text: `Plug-ins: ${q.items.join(", ")}` }) : null,
          q.proof ? h("p", { class: "desc", text: q.proof }) : null,
          q.existing ? h("p", { class: "meta", text: `Already known: ${q.existing.nickname}${q.existing.email ? `, ${q.existing.email}` : ", no address"}.` }) : h("p", { class: "meta", text: "A new nickname." }),
          q.note ? h("p", { class: "meta", text: `Note: ${q.note}` }) : null,
          h("p", { class: "meta mono", text: `Key ${q.key} · asked ${when(q.at)}` }),
          say,
          open1 ? [field("Nickname", nick), field("Plug-ins", items), field("Note", note),
            h("div", { class: "buttons left" },
              act("Grant", async () => {
                const ids = items.value.split(/[\s,]+/).filter(Boolean);
                const body = { note: note.value, items: ids };
                if (nick.value.trim() && nick.value.trim() !== q.nickname) body.nickname = nick.value.trim();
                await ownerCall("POST", `/v1/owner/key-requests/${q.id}/grant`, body);
                await openOwner("requests");
              }, { say }),
              act("Decline", async () => {
                await ownerCall("POST", `/v1/owner/key-requests/${q.id}/decline`, { note: note.value });
                await openOwner("requests");
              }, { say, grey: true, confirm: "Decline it? Its e-mail address is deleted when it's decided." }))] : null)
      );
    }
    return out;
  },

  async authors() {
    const out = h("div", {});
    const nick = input({ placeholder: "nickname" });
    const detail = h("div", {});
    const say = sayLine();
    const show1 = async (n) => {
      detail.textContent = "";
      const a = await ownerCall("GET", `/v1/owner/authors/${encodeURIComponent(n)}`);
      const email = input({ value: a.email || "", placeholder: "no address" });
      const give = input({ placeholder: "an archive id" });
      const say2 = sayLine();
      add(detail, 
        h("div", { class: "card" },
          h("div", { class: "rv-top" }, h("b", { text: a.nickname })),
          h("div", { class: "row" }, field("E-mail (private)", email),
            act("Save", async () => {
              await ownerCall("POST", `/v1/owner/authors/${encodeURIComponent(a.nickname)}/email`, { email: email.value.trim() });
              await show1(a.nickname);
            }, { say: say2 }),
            a.email ? act("Delete it", async () => {
              await ownerCall("POST", `/v1/owner/authors/${encodeURIComponent(a.nickname)}/email`, { email: "" });
              await show1(a.nickname);
            }, { say: say2, grey: true, confirm: `Delete ${a.nickname}'s address?` }) : null),
          h("h2", { text: "Keys" }),
          a.keys.length
            ? h("table", { class: "votes" }, a.keys.map((k) => h("tr", {}, h("td", { class: "mono", text: k.key }), h("td", { class: "dim", text: when(k.at) }),
                h("td", {}, act("Remove", async () => {
                  await ownerCall("POST", `/v1/owner/keys/${k.key}/remove`, {});
                  await show1(a.nickname);
                }, { say: say2, grey: true, confirm: "Remove this key? It stops speaking for its author." })))))
            : h("p", { class: "meta", text: "No keys." }),
          h("h2", { text: "Plug-ins" }),
          h("p", { class: "meta", text: a.items.length ? a.items.join(", ") : "None." }),
          h("div", { class: "row" }, field("Give them", give), act("Give", async () => {
            await ownerCall("POST", `/v1/owner/items/${encodeURIComponent(give.value.trim())}/owner`, { nickname: a.nickname });
            await show1(a.nickname);
          }, { say: say2, grey: true })),
          say2)
      );
    };
    nick.onkeydown = (e) => {
      if (e.key === "Enter") show1(nick.value.trim()).catch((err) => owError(String(err)));
    };
    add(out, h("div", { class: "row" }, field("Nickname", nick), act("Look up", () => show1(nick.value.trim()), { say, grey: true })), say, detail);
    return out;
  },

  async settings() {
    const s = await ownerCall("GET", "/v1/owner/settings");
    const n = h("input", { type: "number", min: "1", max: "20", value: s.votes_needed });
    const say = sayLine();
    const ok = h("p", { class: "ok", hidden: true });
    return h("div", {},
      h("p", { text: "Thumbs up that publish a waiting plug-in. Two thumbs down always hold one for you." }),
      h("div", { class: "row" }, field("Thumbs up needed", n), act("Save", async () => {
        const r = await ownerCall("POST", "/v1/owner/settings", { votes_needed: parseInt(n.value, 10) });
        ok.textContent = `Saved: ${r.votes_needed}.`;
        ok.hidden = false;
      }, { say })),
      say, ok);
  },

  async log() {
    const lg = await ownerCall("GET", "/v1/owner/log");
    if (!lg.log.length) return h("div", { class: "empty", text: "Nothing logged yet." });
    return h("table", { class: "votes log" }, h("tr", {}, h("th", { text: "When" }), h("th", { text: "Who" }), h("th", { text: "What" }), h("th", { text: "" })),
      lg.log.map((l) => h("tr", {}, h("td", { class: "dim", text: when(l.at) }), h("td", { text: l.who }), h("td", { text: l.what }), h("td", { text: l.detail }))));
  },
};

// the owner's tools show for an owner's key; asked once at the start, and whenever the key screen opens
whoami();
