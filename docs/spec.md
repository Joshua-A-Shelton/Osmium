# Osmium — Specification

**Status:** Draft 6 (2026-12-19).

**How to read this spec.** Only items marked **Decided** (with a date)
are settled. Everything else, including architecture described in plain
prose, is a **proposal** until the owner decides it. **Every
architectural decision goes to the owner first**: data structures,
threading, module layout, protocols, file formats, and any algorithm
with design impact. Items marked **[Open]** are known questions; §15
lists both what's decided and what's still open. Names of types, files
and modules are placeholders until confirmed.

Osmium is a code editor / lightweight IDE written in C++, rendered on the
GPU through [Slag](https://github.com/Joshua-A-Shelton/Slag). It talks to
language servers (LSP) and debug adapters (DAP) so that new languages can
be added without changing the editor, and it supports plugins.

It is also a learning project: the owner will read, walk through and debug
all of it by hand. That shapes the code style as much as the goals do (§11).

---

## 1. Goals

In priority order. When two goals conflict, the earlier one wins unless the
owner decides otherwise.

1. **Fast.** The editor never makes the user wait for work they didn't ask
   for.
2. **Low memory.** It uses memory in proportion to what is open, not to
   what *might* be opened.
3. **User friendly.** It works well with no configuration, and its features
   can be found without reading documentation.

Goals are only useful if they can be checked, so each has budgets. They
are measured on the reference machine (the owner's Linux desktop) in a
release build, and checked again before each milestone closes (§13).

| Goal | Budget (initial; revise with data) |
|---|---|
| Fast | Cold start to an interactive window with a file shown: **< 200 ms** |
| Fast | Keypress to the changed pixels on screen: **< 1 frame** at the display rate (no extra frame of latency added by Osmium) |
| Fast | Open a 100 MB file: interactive in **< 500 ms**; a 1 GB file opens and scrolls smoothly |
| Fast | No UI-thread stall over **8 ms** from LSP, DAP, plugins, file I/O or search: all of those are asynchronous |
| Fast | Idle CPU: **~0 %**. Nothing redraws unless something changed (input, a blinking caret, an animation, new data) |
| Low memory | Idle with one small file open: **< 60 MB** resident (the editor process; language servers, debug adapters and plugin hosts are counted separately). GPU driver overhead is measured separately and tracked |
| Low memory | Opening a file costs roughly its size once, not several times over (no full UTF-16 copy, no per-line objects) |
| User friendly | C++ and C# work after installing their language servers, with no Osmium configuration |
| User friendly | Every command is reachable from the command palette, with its keybinding shown next to it |

Budgets are a starting point, not a promise. If one turns out to be
unrealistic (e.g. the Vulkan driver's own footprint), the budget is revised
in a decision note rather than quietly missed.

## 2. Non-goals

- Not a web-technology editor: no browser engine, no JavaScript runtime.
- Not a full Visual Studio / CLion replacement in v1: no visual designers,
  profilers, refactoring engines of its own, or project-system wizards.
  Language intelligence comes from language servers.
- No remote development (SSH / containers) in v1.
- No built-in AI features in v1. They can arrive later as plugins.
- No notebooks, no rich-text or WYSIWYG editing.
- Not a game-engine editor; Crucible has its own.

## 3. Platforms

| Platform | Priority | Graphics (through Slag) | Windowing (through SDL3) |
|---|---|---|---|
| Linux x64 | Primary | Vulkan | Wayland, X11 |
| Windows 10/11 x64 | Secondary | D3D12 (Vulkan also compiled in) | Win32 |
| macOS 26+, Apple silicon | Future | Metal (Slag 2.0) | Cocoa |

- ARM64 must compile (it becomes supported with macOS). No 32-bit, no
  big-endian, no x86-only code without a portable fallback.
- Compilers: GCC 14+, Clang 18+, current MSVC. (Slag accepts GCC 13 and Clang 17, but Osmium is C++23 and uses `<print>` and `std::expected`, §11.)
- **GPU baseline is inherited from Slag:** Vulkan 1.4 with
  `VK_EXT_descriptor_heap` (Mesa 26.2+, NVIDIA 610+, recent AMD), D3D12
  with Enhanced Barriers and Shader Model 6.8. **Accepted (2026-12-19):**
  Osmium is the owner's personal editor and always runs on machines that
  meet this baseline. There is no fallback renderer; on unsupported
  hardware Osmium reports why (through Slag's debug callback) and exits.

## 4. Licensing and dependencies

Osmium is licensed under **zlib**.

Dependencies must be permissive: zlib preferred, MIT/BSD/Apache-2.0
acceptable. No copyleft (GPL, LGPL, MPL), no paid licenses. Every
shipped dependency's notice goes in `licenses/`.

**Rule: every dependency is cleared with the owner first, without
exception.** That covers libraries linked into Osmium, header-only
libraries, vendored or copied code, build-time tools, and test-only
libraries. Being listed in §4.1 as *proposed* is not approval. Each
approval is recorded in a decision note with the dependency's license and
the reason it was accepted.

The aim is few dependencies. The rule of thumb: depend on a library when
the problem is a *domain of its own* that would take months to get right
(font rasterization, text shaping, cross-platform windows and IME); write
it ourselves when it's a contained problem that's also worth learning
(JSON, the text buffer, the terminal emulator, the UI).

### 4.1 Proposed dependency list

| Dependency | License | Use | Status |
|---|---|---|---|
| Slag (`metal` branch) | zlib | GPU abstraction | Required by the owner |
| SDL3 | zlib | Windows, input, IME, clipboard, DPI, display info | Approved (2026-12-19) |
| FreeType | FTL (BSD-style; credit in documentation). FreeType is dual-licensed; we use the FTL, never the GPL option | Glyph rasterization | On hold until the text-rendering evaluation (§10.4) |
| HarfBuzz | Old MIT | Text shaping (ligatures, combining marks, complex scripts); can also supply glyph outlines | On hold until §10.4 |
| msdfgen (core only) | MIT | Multi-channel signed distance field generation | Not used: we write our own MSDF generator (§10.4, decided 2026-12-19) |
| .NET runtime and SDK | MIT | Runs the plugin host (§9.3); the SDK builds it. Not linked into the editor | **Approved (2026-12-19)** |
| doctest | MIT | Tests only, never shipped | **Approved (2026-12-19)** |
| xUnit (`xunit.v3.mtp-off` 4.0.4, the form without Microsoft's telemetry packages, and the packages it needs) | Apache-2.0; Microsoft's packages MIT or the .NET library license | Tests of the C# code only, never shipped | **Approved (2026-12-26)** |
| Slang | Apache-2.0 with LLVM exception | Build-time shader compiler (as in Slag), never shipped | **Approved (2026-12-19)** |
| libwayland-client, its headers and `wayland-scanner`; the `xdg-toplevel-drag-v1` protocol file (in `third_party/wayland/`) | MIT | Dragging tabs between windows on Wayland (§10.5). Linux only. The library is loaded at run time; the rest is for building, and without it Osmium builds without this | **Approved (2026-12-22)** |
| JetBrains Mono | SIL OFL | The bundled default editor font, in `assets/fonts/` with its license | **Approved (2026-12-19)** |

**Fonts. Decided (2026-12-19):** Osmium bundles one OFL-licensed coding
font, **JetBrains Mono** (chosen 2026-12-19), so it looks the same everywhere out of the
box. OFL only requires that modified versions of the font file stay
under OFL; Osmium's code is unaffected. Users can also pick any installed
font, which Osmium finds with its **own scan** of the standard font
folders (no fontconfig).

**Two fonts, decided and built (2026-12-23):**

- **Files' text** is in `editor.font`: JetBrains Mono unless changed. It
  must be monospace, as that text is placed on a grid of columns.
- **Menus, tabs, panels, the title bar and the status line** are in
  `window.font`: **the desktop's own** unless changed (`"system"`). KDE says
  which that is in `kdeglobals`, and Windows when it's asked. Elsewhere it's
  the first one there of a few usual ones. Its characters follow each other
  by their own widths (`text/Typeface.h`), without kerning.
- A font is named by its family (then it's the one nearest to regular) or
  its full name. Files with a fitting name are looked at first, which takes
  under a millisecond; one that isn't there takes about 8, with 700 fonts.
- The bundled font stands in for a font that can't be used, with a message
  if the settings named it, and for single characters a font doesn't have,
  such as ▸ and ●.
- Fonts with CFF outlines (most .otf files) and collections (.ttc) can't be
  used yet, and of a variable font only its default weight.

### 4.2 Written in-house (no dependency)

JSON (LSP, DAP, settings), the text buffer, the UI toolkit, the terminal
emulator (VT parser and screen grid), the regex engine used for search,
process spawning and pipes, PTYs (`forkpty`/`posix_openpt` on Linux,
ConPTY on Windows), file watching (inotify, `ReadDirectoryChangesW`,
FSEvents later), syntax lexers for the built-in languages, and the
plugin IPC.

### 4.3 External programs (spawned, never linked or bundled)

Language servers (clangd; a C# server, §8.2), debug adapters (lldb-dap,
gdb's DAP mode, netcoredbg), shells, and build tools. Osmium only starts
them as separate processes, so their licenses don't affect Osmium's. We
don't redistribute them in v1. We find them on `PATH` or through settings,
and say clearly how to install one when it's missing.

## 5. Features

### 5.1 v1 (the 1.0 release)

**Editing**
- Open, edit and save files of any size (§7); UTF-8 primary; detect
  UTF-16 (BOM) and convert; preserve line endings and the final newline.
- Unlimited undo/redo with sensible grouping; multiple cursors and
  selections; column (box) selection.
- Find/replace in file (literal, whole word, case, regex); find in files
  across the workspace.
- Auto-indent, bracket matching, auto-closing pairs, comment toggle.
- Syntax highlighting (§8.4), with semantic highlighting from the
  language server layered on top.
- Tabs, split panes (horizontal/vertical), minimap (**Decided
  2026-12-19:** in v1) and scrollbar (§8.6).

**Workspace**
- Open a folder as the workspace; file tree with create, rename, delete
  (to the OS trash), and live updates from the file watcher.
- Fuzzy file finder (quick open), recent files and workspaces.
- Respect `.gitignore` in the tree and in search (our own parser for the
  pattern syntax).

**Language intelligence (LSP)**
- Diagnostics, completion, hover, signature help, go to
  definition/declaration/implementation/references, document and
  workspace symbols, rename, code actions, formatting, semantic tokens,
  inlay hints.
- C++ (clangd) and C# working out of the box once their servers are
  installed.
- Any other language added through configuration (server command + file
  patterns + lexer), which is how the owner's own language gets support.

**Integrated terminal**
- One or more terminal panels running the user's shell in a PTY.
- xterm-compatible enough for shells, editors (vim, less), and colored
  build output: our own VT parser, 256-color and truecolor, alternate
  screen, scrollback, mouse reporting, bracketed paste.

**Build and run tasks**
- Tasks defined per workspace (command, arguments, working directory,
  environment), with auto-detected presets for CMake (`CMakePresets.json`)
  and `dotnet`.
- Output in a panel; compiler errors parsed (GCC/Clang/MSVC/`dotnet`
  formats) into a Problems list, clickable to the source location.

**Debugger (DAP)**
- Launch and attach; breakpoints (line, conditional, logpoints); step
  in/over/out, continue, pause; call stack, threads, variables, watch
  expressions, debug console.
- Adapters: lldb-dap or gdb (C++), netcoredbg (C#). Configured per
  workspace with launch configurations.

**Plugins** (§9)
- Plugins in a separate host process, so a crash can't take down the
  editor; language to be decided (§9.3).

**Usability**
- Command palette listing every command with its keybinding.
- Keybindings are remappable, with defaults that follow common
  conventions (Ctrl+S, Ctrl+P, Ctrl+Shift+P, F12, ...), so users coming
  from other editors feel at home.
- Light and dark themes, and user themes.
- Settings in a readable file with defaults documented inline; a settings
  UI later (§5.2).
- Session restore: open files, cursor positions, layout, unsaved changes
  (hot exit).
- Per-monitor DPI scaling; font and UI zoom.
- Notifications for problems (server not found, server crashed, plugin
  crashed), each saying what to do about it.

### 5.2 After v1 (not designed yet, but not ruled out)

Settings UI, git integration (status in the tree, diff view, blame),
macOS, plugin panels (§9.5), accessibility through screen
readers (§14, R4), remote development, snippet support, a more complete
Vim mode.

## 6. Architecture

### 6.1 Processes

```
 ┌───────────────────────── osmium (editor process) ─────────────────────────┐
 │  main thread: SDL events → input → editor model → UI → Slag rendering     │
 │  I/O thread(s): pipes to child processes, file watching                   │
 │  worker pool: file loading, search, indexing, syntax lexing               │
 └───────┬──────────────┬───────────────┬─────────────────┬──────────────────┘
         │ JSON-RPC     │ DAP (JSON)    │ plugin IPC      │ PTY
   language servers  debug adapters  osmium-plugin-host  shells / tasks
   (clangd, ...)     (lldb-dap, ...)  (loads plugins)
```

Everything that can crash, hang, or be slow and isn't the editor's own
core (language servers, debug adapters, plugins, shells) runs in another
process. The editor keeps working when any of them dies, and offers to
restart it.

### 6.2 Threads

**Decided (2026-12-19).**

- **Main thread.** Owns SDL, the editor model, the UI and all Slag
  submissions. It never blocks on I/O or on another process. It sleeps in
  `SDL_WaitEvent` when there's nothing to do.
- **I/O thread(s).** Read and write the child-process pipes, parse
  JSON-RPC messages into typed messages, and post them to the main thread
  (which is woken with `SDL_PushEvent`, safe to call from any thread).
  **One I/O thread per child process**: with only a handful of children,
  that is simpler to follow than one thread multiplexing every pipe
  (`epoll` / overlapped I/O). Revisit only if the number of children
  grows.
- **Worker pool.** (Built in M1, for loading files opened from the
  dialog, 2026-12-19.) A small fixed pool (CPU count − 1, at least 1) for
  file loads, search, lexing large files and similar work. Jobs operate on
  immutable rope snapshots (§7), so they need no locks on text.

Ownership rule: the main thread owns mutable editor state. Other threads
get immutable snapshots or messages, and hand results back by message.
No shared mutable state between threads beyond the message queues. That
keeps the threading debuggable by hand.

### 6.3 Modules

**Decided (2026-12-19):** one repository, one CMake project. Each module
is a static library with a narrow interface; dependencies point downward
only, and CMake's target links enforce it. A module's library is created
only when a milestone first needs it (M0: `core`, `platform`, `render`,
`app`). Osmium has no public API, so headers sit next to their sources
(`src/buffer/Rope.h`, placeholder); tests live in `tests/`. Module names
below are placeholders.

```
app            main(), startup, wiring
  ├─ editor    views, cursors, commands, keymaps, settings, themes
  ├─ project   the opened folder: file tree, file watcher, search, tasks, .gitignore
  ├─ lsp       LSP client: lifecycle, capabilities, requests, document sync
  ├─ dap       DAP client: sessions, breakpoints, stack, variables
  ├─ terminal  PTY session, VT parser, screen grid, scrollback
  ├─ plugin    editor side of the plugin API; IPC; host supervision
  ├─ ui        layout, widgets, input routing, focus, drawing commands
  ├─ text      font reading, shaping, glyph cache, text layout (§10.4)
  ├─ render    2D renderer on Slag: quads, glyphs, clip rects, atlases
  ├─ buffer    text storage (§7), line index, edits, undo, snapshots, encodings
  ├─ platform  SDL3 wrapper, processes, pipes, PTYs, file system, paths
  └─ core      strings/UTF-8, JSON, logging, assertions, memory accounting
osmium-plugin-host   separate executable: loads plugins, speaks plugin IPC
```

`buffer`, `core` and the protocol parts of `lsp`/`dap`/`terminal` never
touch SDL or Slag, so they can be unit-tested without a window or a GPU.

## 7. Text buffer

The buffer is the heart of the editor, and the main lever on both speed
and memory.

**Decided (2026-12-19): a persistent B-tree rope.**

- Text lives in **leaves** holding chunks of UTF-8. **Internal nodes**
  have many children and record a summary of everything below them (at
  least the byte count and the newline count). A 1 GB file is only a few
  levels deep.
- **Persistent:** nodes are never modified once built. An edit copies
  only the path from the root to the changed leaf and shares the rest;
  the old root stays valid. Nodes are freed through thread-safe reference
  counts when no version uses them any more. This gives:
  - **snapshots for free**: a snapshot is a pointer to a root;
  - **lock-free reading from other threads**: workers, LSP sync and the
    plugin IPC read their snapshot while editing continues;
  - **simple undo**: a past version is a past root.
- Chosen over a piece table because it stays compact over long editing
  sessions (memory ≈ the current text plus a few percent), reads in
  contiguous chunks (fast lexing, search and drawing), and makes
  snapshots and threading straightforward. Its cost: opening a file
  copies it into leaves, and a file needs about its own size in memory
  (see §7.2). The same family of structure is used by Zed, Helix and
  Lapce.

**Decided (2026-12-19), first version (built in M1, ahead of M2):**

- The **whole rope is built now**, edits included, so M1's file view
  already reads the real buffer.
- Nodes are shared through **our own intrusive, atomic reference count**
  (a small smart pointer in `core`), not `std::shared_ptr`.
- Start with leaves of **512–1024 bytes** and nodes of **8–16 children**,
  then measure load time and memory on large files before settling.

**Measured (2026-12-19, release, 100 MB of code-like text):** built in
52 ms, 6 levels, 98,040 leaves; node memory 4.2% over the text; a
one-byte insert 1.7 µs; line start / line of an offset about 0.3 µs.
Opening that file in the M1 view (read, rope, widest-line scan, on a
worker) takes 159 ms; the process then holds 157 MB; a frame deep in the
file takes 0.36 ms of CPU and 13 µs of GPU. Leaves never split a UTF-8
sequence or a CRLF where the rope chooses the cut; an edit can still
leave a CR and its LF in neighboring leaves, so readers don't depend on
where leaves end.

**Known limit (M1 view):** each visible line is read from its start up to
the last visible column, since columns don't map simply to bytes (tabs,
multi-byte and invalid characters). A very long line therefore costs
more the further right the view is scrolled: on a 1 MB one-line file,
0.03 ms of layout per frame at the start, 0.5 ms at column 100,000 and
2.4 ms at column 900,000 (release, 2026-12-19). A per-line index from
columns to bytes, built for long lines, would make it constant; to be
designed with editing (M2), since edits must keep it current.

**Decided (2026-12-21), undo:** the rope stays persistent (it gives the
lock-free snapshots above); undo is a **log of edits**, each recording
where it happened, what it removed and what it inserted, so undo applies
the reverse. Old rope versions are not kept for undo, so undo costs
memory in proportion to the text changed, not to the nodes rebuilt.
Grouping: **consecutive typing is one group** until a pause of about a
second, a cursor move, or a switch between typing and deleting; every
other command (paste, cut, newline with indentation, ...) is a group of
its own. Undo restores the cursors as they were before the group, redo
as they were after it.

Details still to decide (proposals):

- Final leaf size and branching factor, by measurement.
- A leaf never splits a UTF-8 sequence or a CRLF pair across a boundary.
- What else the node summaries record (e.g. UTF-16 counts, if LSP
  servers that need them turn out to be common).
- How many undo groups are kept (unlimited for now, as §5.1 asks).

Requirements the rope must meet:

- Edits anywhere in the file in O(log n), whatever the file size.
- Offset ↔ line/column lookups in O(log n) (internal nodes cache byte and
  newline counts).
- Content stored as **UTF-8**: no per-line objects, no second copy in
  another encoding.
- Cheap immutable **snapshots** that other threads can read (workers, LSP
  sync, plugin IPC) without locks.
- Undo/redo with sensible grouping.
- Large files (§1's 100 MB and 1 GB budgets): see §7.2.

**Encodings, decided and built (2026-12-23).** In memory all text is UTF-8;
`buffer/Encoding.h` converts a file when it's read and when it's written.

- There are four: UTF-8, UTF-8 with a byte order mark (BOM), UTF-16 LE and
  UTF-16 BE. They're told **only by the BOM** the file starts with; nothing
  is guessed. Everything else is opened as UTF-8, with a mark for each
  invalid byte.
- **A file is saved in the encoding it had.** The BOM isn't part of the text
  that's shown and edited, and saving writes it again.
- The status line shows the encoding. `file.encoding` (Ctrl+K Ctrl+E, and in
  the File menu) changes it, which counts as an unsaved change until the
  file is saved, but isn't in the undo history.
- **Damaged text is kept.** Half of a UTF-16 pair is three bytes in memory,
  shown as one U+FFFD, and saved as it was. A file with an odd number of
  bytes isn't taken for UTF-16. Changing between UTF-8 and UTF-16 is refused
  if something invalid in the text would be lost.
- Finding and replacing in files work in UTF-16 files too, and those stay
  what they were. Positions in the results are the UTF-8 text's.
- The backup of unsaved text (§10.7) is UTF-8, with the encoding noted.

### 7.2 Large files **[Open]**

A rope normally loads the whole file into its leaves, so a 1 GB file
needs about 1 GB of memory. Two options:

- **Relax the budget:** files are loaded fully; §1's 1 GB target becomes
  "opens and scrolls smoothly, using about its size in memory".
- **Hybrid leaves:** a leaf may point into a memory-mapped copy of the
  file until it's edited. Low memory for huge files, but more complexity,
  and the usual mapping hazards (the file changing underneath us on
  Linux, file locking on Windows).

Proposal: load files fully for now (M2), and decide before 1.0 whether
huge files are common enough to justify the hybrid.

### 7.3 Positions

**Decided (2026-12-24).**

Positions inside Osmium are byte offsets. LSP positions are
(line, character), where "character" defaults to UTF-16 code units.
Osmium asks for UTF-8 position encoding (LSP 3.17
`general.positionEncodings`), which clangd supports, and converts to
UTF-16 per line for servers that don't.

## 8. Language support

### 8.1 LSP client

**Decided (2026-12-24)**, with the first step of M6 (clangd, reported problems,
notifications), which is built:

- **Groundwork:** as below, in a child process with one I/O thread for each.
- **Starting:** with the first file of a language, without asking. Also for a
  file opened without a folder. Files over 5 MB aren't sent to servers; the
  status line says so once.
- **Which program:** the language's file has it (`"server"`: the program and its
  arguments, or null for none). One setting turns all servers off. A project's
  settings can turn them off, but never name a program.
- **After a crash:** restarted after 1, 2, then 4 seconds. If it crashes again,
  it stays off, with a notification that has a Restart button. Ten minutes
  without a crash start the count again.
- **Index:** clangd indexes the whole project, at its `low` priority (the middle
  one of three).
- **Build flags:** Osmium looks for `compile_commands.json` in the project and its
  build folders, and has clangd use the one written last; a setting can name a
  folder instead. When another becomes the newest, clangd is restarted with it,
  and a notification says so. A CMake project without one gets a notification
  that says how to turn it on. Nothing in the project is changed.
- **Problems in the text:** a wavy line under errors (`error`) and warnings
  (a new theme color, `warning`: amber; KDE's own with the desktop's theme), and
  marks in the scrollbar and minimap. Hints get a faint dotted line. The message
  is in a small box when the pointer rests on it, or below the line after F8.
- **F8 / Shift+F8:** the next or previous error or warning, on to the next file
  that has some, and around. Not to hints.
- **Problems panel** (Alt+6): by file, hints last; a click goes there. The first
  time, it's below the text, across the bottom. The status line counts the errors
  and warnings of all files that servers have reported on, and opens it.
- **Notifications:** a small box at the bottom right, with buttons. It stays if
  there's something to do, else it goes after some seconds. It never takes the
  keyboard.

**Details of these** (Decided 2026-12-24):

- The settings' names: `languages.servers`, and `cpp.buildFolder` (a folder seen
  from the project's).
- Ctrl+K Ctrl+Shift+L restarts the servers (every command has a key).
- Alt+6 gives the panel the keyboard, and hides it when it has it already.
- The status line shows no count while there are no errors or warnings.
- Notifications go after 8 seconds; there are 4 at most. The message box comes
  when the pointer has rested for 0.4 seconds.
- The message box is at most 560 wide (logical), with up to 5 problems and 14
  lines of each. A server's longer notes are shown as they come, up to that.
- The color for warnings: `#E8B04A` in the dark theme, `#8A5200` in the light one.
- The notifications' texts, as they are in `LanguageServers.cpp`.

**Decided (2026-12-24)**, for the second step of M6 (completion, hover, go to
definition; built together):

- **Go to definition:** F12, or a click with Ctrl held, which underlines the name
  under the pointer like a link. On the definition itself it goes to the
  declaration. If there are several, a box lets the user pick one. The name with
  Ctrl held is underlined and in the accent color; the pointer is a hand.
- **Read-only tabs:** a file outside the project's folder that go to definition
  opened. Not if no folder is open; and opening it in any usual way makes it an
  ordinary one. The status line says "read-only".
- **Back and forward:** Ctrl+Alt+Left and Ctrl+Alt+Right, over all larger jumps:
  definitions, search results, problems, go to line, other files, and clicks or
  Find Next more than 10 lines away. One list for all windows and panes, of the last 100 places,
  not kept for the next start or when another folder is opened. With no place to
  go to, nothing happens. It goes back to the same pane if that's still
  there.
- **Hover:** the declaration in syntax colors and its comment, in the message
  box, below any problem there. When the pointer rests, or at the cursor with
  Ctrl+K Ctrl+H. Between the two what the declaration doesn't say: a constant's
  value, and the type if it has `auto`.
- **Completion list:** opens while typing (from a word's first letter, after `.`,
  `->` and `::`) and with Ctrl+Space. Not by itself in comments and strings, but
  for the file names of `#include`. The first row is selected; if the word is
  exactly that already, the list closes, so that Enter makes a new line.
- **Accepting:** Enter inserts, Tab also replaces the rest of the word.
  Punctuation is only typed. A function gets its parentheses, with the cursor
  between them, or after them if it has no parameters.
  A template gets its angle brackets in the same way. A missing `#include` is
  added, and one undo takes back both; the list has the header's name at the
  right of such suggestions.
- **In the list:** Up and Down go around at the ends, PageUp and PageDown go by a
  page. A click selects, a double click inserts. Escape closes it, and so does
  moving the cursor away from the word.
- **Its look:** at most 10 rows, each with the name in its syntax color, the
  parameters and the type, which is muted and lined up at the right. The letters
  that match aren't marked. Code in it and in the hover box has the editor's font
  at its size, all else the interface font at 13. The list is as wide as its widest
  visible row, 560 at most. The selected one's documentation is in a box beside
  it, 400 wide and 14 lines at most. In the hover box, declaration and comment have
  14 lines each at most.
- **Several cursors:** suggestions are for the main one; what's accepted goes in at
  each that has the same letters before it.

**Details of these** (Decided 2026-12-25):

- Hover and Ctrl+click are for names, not for operators such as `+`.
- A type too long for its row follows the parameters and is cut off, instead of
  being lined up at the right.
- The list has fewer than 10 rows if neither side of the line has room for them.
  The documentation box isn't shown if it fits on neither side of the list.
- Accepting a folder in an `#include` doesn't open the list for what's in it;
  typing the next letter does.
- Deprecated suggestions look like all others.
- In a read-only tab, saving, undo, replace and changing the encoding are refused
  as well, with "This file is read-only". Save As makes an ordinary copy.
- If the cursor moves or the text changes before a definition is found, nothing is
  jumped to.

**Decided (2026-12-25)**, for the third step of M6 (references, implementations,
rename):

- **Keys:** Shift+F12 Go to References (`go.references`), Ctrl+F12 Go to
  Implementations (`go.implementations`), F2 Rename (`code.rename`), Ctrl+K Ctrl+Z
  Undo Rename (`code.undoRename`), Alt+3 Show or Hide References
  (`references.toggle`, works like Alt+6). While a name is typed, Alt+C is
  "Rename: In Comments and Strings" (`rename.inComments`); in the panel, Escape is
  "References: Back to Text" (`references.leave`).
- **Menus:** the first two below Go to Definition in Go, the two for renaming below
  Show Documentation in Edit, the panel below Problems in View.
- **Implementations** work like definitions: one is gone to, several are in a box
  to pick from.

References:

- **A panel of its own**, the first time beside Problems at the bottom. By file, in
  the file tree's order, with their rows shown; a row has the line's number and the
  line, with the name marked as in the Search panel, and the same keys, Delete too.
  Shift+F12 opens it and gives it the keyboard, with the first row selected.
- **What's listed:** places in the opened folder, with a note on how many others
  there are; all of them if no folder is open. The declaration and definition too,
  with a muted word at the right edge that says so.
- **While clangd is indexing**, what it knows is listed, with a note. When it's
  done, Osmium asks again by itself.
- **After edits** the rows move along, and places that were deleted go. New uses
  come with the next Shift+F12.
- **At most 10,000**, with a "+" if there are more.
- A new list replaces the one before, which stays until then, and also if nothing is
  found; the panel isn't opened then. It's emptied when another folder is opened, and
  not kept for the next start. With several cursors, the main one's name counts.
- **F4 and Shift+F4** go through the list that was used last, this one or the search
  results. They're called "Next Result" and "Previous Result" now.

Rename:

- **Typed in the text itself.** The old name is selected; its other places in the file
  change along. The one that's typed in has a thin outline in the accent color, the
  others have the `match` background. With several cursors only the main one stays.
- **Keys stay within the name** as in a text field; Ctrl+Z only undoes typing in it.
  Suggestions and hover boxes don't open. Enter renames. Escape, a click elsewhere or
  another tab cancels: the old name is back. So does Enter with an unchanged or empty
  name, and if clangd stops meanwhile.
- **A small box below the name** has a button for comments and strings, and shows why
  a name is refused (in clangd's words). The name stays editable then.
- **It asks first if other files change**, with the number of places and files. Cancel
  goes back to typing.
- **While clangd is indexing it's refused**, as clangd would miss places without saying
  so. Except for names that exist only within one function.
- **Files outside the opened folder:** if one would change, nothing is renamed, and the
  box names it.
- **No limit** on the number of files (clangd's own is 50).
- **Closed files are changed on disk**, open ones in their tab, where they're unsaved
  and it's one step for undo. All are checked first: if a place hasn't the old name any
  more, nothing is changed. A file that changes while they're written is left out, and a
  message says so. It takes turns with saves, and Osmium doesn't quit meanwhile.
- **Undo Rename** takes back the latest one, also within one file, except in files
  edited since. It's independent of Undo Replace in Files.
- **Comments and strings:** off at first; the setting `languages.renameInComments`
  changes that. Whole words with the same case, in the project's C++ files that git
  doesn't ignore; Osmium's highlighting tells what's a comment or a string. Those in
  this file change along while typing, all are in the question's numbers.
- **Macros:** clangd doesn't rename within their definitions. If the old name is in
  some, a notification says so, and its button lists them in the references panel.

Texts (with example names):

- Panel: "References"; "grow: 11 references in 4 files (30 outside the folder)";
  "Still indexing…"; "declaration", "definition".
- "No references were found"; "No implementation was found".
- "In comments and strings"; "This can't be renamed"; "clangd is still indexing the
  project. Try again when it's done"; "Also used outside the folder, in l.h".
- "Rename 'grow' to 'enlarge' in 11 places in 4 files? Files that aren't open are
  changed on disk at once.", with Rename and Cancel.
- "Renamed 11 places in 4 files"; "Nothing was renamed: b.cpp has changed meanwhile";
  "Took back the rename in 4 files"; "There's no rename to undo".
- "'size' is also in 2 macro definitions, where it wasn't renamed.", with Show.

**Details of these** (Decided 2026-12-25). References and implementations:

- Rows that were deleted while clangd indexes stay out when the full list arrives.
  The selected row and folded files stay so. A row whose name is edited by hand
  stays; it goes only if the name is deleted.
- A row with a definition and a declaration says "definition". So does the
  definition of an overriding function; those of base classes have no word.
- Opening a row puts the cursor in front of the name, with nothing selected.
- "Still indexing…" is on the same line as the numbers, after them.
- Problems opens beside References if that was there first. The panel's place is
  remembered, but it starts empty.
- The list goes by the new name after it was renamed, and by the old one after Undo
  Rename.
- Texts: "No references"; "No references in the folder, 30 outside it"; "size: 2
  places in macro definitions"; "Type to find an implementation"; "No matching
  implementation".

Rename, while the name is typed:

- F2, Shift+F12 and Ctrl+F12 do nothing if the cursor moved or something was typed
  before clangd answered. Neither does Enter if the name was typed on meanwhile.
- A click in the name moves the cursor, dragging selects a part of it and a double
  click all. PageUp, PageDown and the like do nothing.
- The wheel, the scrollbar and the minimap only scroll. Any other command ends it,
  zoom and the palette too.
- The reason why a name is refused has a red bar at its left, as errors have.
- `languages.renameInComments` is only the user's to set, not a project's: "Whether a
  rename starts with comments and strings included. Alt+C switches it for one rename."

Rename, once it's accepted:

- After Enter the cursor stays where it was in the name.
- If a file can't be written, nothing is renamed: "Nothing was renamed: b.cpp can't be
  written". If writing fails later on, that file is left out and the message says why.
- A name that exists only within one function: comments and strings change only in its
  file, and macros aren't reported. The same without an open folder, but that macros
  in the file are.
- The names of files in `#include` lines aren't strings here: they stay as they are.
- Files that can't be read, have more than 100 MB or aren't text are skipped without a
  message.
- The search results are searched again, as after Replace in Files. Show gives the
  panel the keyboard.
- "Renaming… 32 of 90 files"; "Undoing… 32 of 90 files"; "Still renaming. Try again when
  it's done", for quitting and for the next F2 too; and after the numbers, ". 1 file was
  left alone, changed meanwhile" and ". 1 file failed: (reason)".

- Our own JSON parser/writer and a hand-written subset of LSP 3.17 types:
  only the messages we use, as plain structs with explicit parse/write
  functions. No code generation, so the code can be read and stepped
  through.
- Incremental document sync (`didChange` with ranges), which comes
  directly from the buffer's edit stream.
- Requests can be cancelled (`$/cancelRequest`) and are versioned:
  results for a stale document version are discarded.
- The server's capabilities decide which UI features appear.
- One server instance per (language, workspace root). Crash → notify →
  restart with backoff, and stop after repeated crashes.

### 8.2 Language configuration

A language is data, not code:

```jsonc
// placeholder format (see §10.2)
"languages": {
  "cpp": {
    "files": ["*.cpp", "*.cc", "*.h", "*.hpp", "*.inl"],
    "server": { "command": "clangd", "args": ["--background-index"] },
    "lexer": "cpp",
    "comment": { "line": "//", "block": ["/*", "*/"] },
    "pairs": ["()", "[]", "{}", "\"\"", "''"]
  }
}
```

- **C++:** clangd (reads `compile_commands.json`; Osmium offers to turn
  on `CMAKE_EXPORT_COMPILE_COMMANDS` for CMake projects).
- **C#:** **Decided (2026-12-19):** Roslyn's language server
  (`Microsoft.CodeAnalysis.LanguageServer`, MIT source, the most
  complete) is the default. It needs a few non-standard messages (such as
  opening a solution or project), which Osmium implements. Other servers
  (csharp-ls, OmniSharp) still work through configuration.
- **The owner's language:** gets a language entry, a lexer definition,
  and its own LSP server. Nothing in Osmium is specific to C++ or C#
  beyond default configuration and task presets.

### 8.3 Debug adapters (DAP)

The same pattern as LSP: our own client for the subset of DAP we use,
adapters spawned as processes and configured per language. Debugging the
owner's language later needs only a DAP adapter for it.

### 8.4 Syntax highlighting

Highlighting must be instant (before any server has started) and must not
need a server at all. **[Open — deferred]** Two options:

- **(a) In-house lexers.** A small, data-driven lexer format (keywords,
  string/comment/number rules, nesting states) with incremental
  re-lexing from the edited line onward. No dependency, easy to
  understand, and easy to write one for a new language. Less precise
  than a parser; semantic tokens from LSP fill in the rest.
- **(b) Tree-sitter** (MIT). Real incremental parsing, great precision,
  and it also gives folding and structural selection. But it's a sizable
  C dependency, each grammar is a generated C file of its own (most MIT,
  each to be checked), and the owner's language would need a grammar
  written in JavaScript to generate it.

**Status (2026-12-19):** the owner deferred this decision. M5 starts
with (a), the cheaper one to try; tree-sitter is revisited later. Either
way, **LSP semantic tokens** are layered on top: they come from the real
compiler, so they stay correct when a language gains new syntax and the
first-pass highlighter lags behind. Trade-offs as discussed: an
outdated lexer mis-colors a token, while an outdated tree-sitter grammar
can mis-color a whole block; tree-sitter gives structure (folding,
outline, selection) without a server, while lexers need no dependency,
use less memory, and are trivial to write for the owner's language.

**Lexers, decided and built (2026-12-23).**

- **Rules are regular expressions in states**, run by our own engine
  (§10.6): it takes all rules of a state at once, however many there are, and
  says which one matched. The first rule that matches counts, so an order can
  be relied on. A state may end at the line's end, or at a text that the rule
  leading to it captured: that's enough for C++'s raw strings and C#'s strings
  with code in them.
- **One file per language**, `languages/<name>.json` in the configuration
  folder, with the patterns for its files' names. C++, C# and JSON are built
  in; a file with the same name takes the place of one, and the user's
  patterns count first. `language.edit` (Ctrl+K Ctrl+L) opens the one for the
  file in front, and first makes it: a copy of the built-in one, or for an
  unknown kind of file a small example. It applies when saved in Osmium, and
  mistakes are reported with their line. The format is explained at its top.
  It also has the comment marks and pairs the editing helpers go by (§8.5).
  The server comes with M6 (§8.2 was written before this).
- **Only the state each line starts in is kept**: 4 bytes a line. Lines are
  read again whenever they're drawn. After an edit, states are found again
  from there until one is what it was before: up to 256 KB at once, the rest
  by a worker on a snapshot, 4 MB at a time. A line that isn't reached yet is
  plain, or as it was.
- **It guesses little**: what's certain has colors, and a name followed by
  "(" is a function. Other names stay plain until the server knows them.
- Themes have eight more colors: `comment`, `keyword`, `type`, `function`,
  `string`, `escape`, `number`, `directive`. With the desktop's colors
  (§10.5), which have none for code, it's those of the built-in theme, made
  readable on that background.
- Known limits: only the first 20,000 bytes of a line are looked at. LINQ's
  words (`from`, `select`) aren't keywords in C#, as they're names too.

Measured on Osmium's own sources: about 155 MB/s, so a file of 100 MB takes
0.65 s on a worker; the lines in sight take 0.01 ms a frame; loading the
languages takes 0.4 ms at startup.

### 8.5 Editing helpers

**Decided and built (2026-12-23).** They go by a language file's `"comment"`
and `"pairs"` (§8.4). A file without a language, or a language without those,
is edited as before. Brackets in strings and comments never count.

- **Indentation is the file's own**: when it's opened, its lines (the first
  256 KB) tell tabs or spaces, and how many. One that doesn't say follows
  `editor.insertSpaces` (true) and `editor.tabWidth`; a project can set both.
  The status line shows it, and `file.indentation` (Ctrl+K Ctrl+I) chooses
  another, for as long as the file is open.
- **Closing pairs** are added where nothing follows: before a blank, a closing
  bracket or the line's end, and not in strings or comments. A quote isn't
  closed right after a letter, a digit or another quote. Typing a closing one
  that was added steps over it; one that was typed isn't. Backspace in an empty
  pair takes both. A selection goes between the two. `editor.closePairs` turns
  it all off; it's the user's, not a project's.
- **Enter** goes one level deeper if a bracket of the line is still open, and
  after the line that closes one, back to where the opening one's statement
  began. Between a pair, the closing one gets a line of its own. A **closing
  bracket** typed first in its line goes to its opening one's level.
- **Pasted lines** are moved to the level they land in: the cursor's column, or
  at a line's start what the lines above say (labels and directives aren't
  asked). They're all moved by as much, so they keep their shape; what a string
  goes on in, and directives, stay. That's an **undo step of its own**: one undo
  leaves the text as it was copied, the next takes it out. More than 256 KB is
  pasted as it is.
- **Tab** with a selection over several lines indents them, **Shift+Tab**
  outdents the cursors' lines. **Ctrl+/** makes the lines comments, all in one
  column, or if they all are, text again; with block comments if the language
  has no others.
- **The bracket at the cursor** and its other one have a frame; one without
  another has it in the error color. **Ctrl+Shift+\** goes there and back. The
  32 KB nearest are searched at once, the rest by a worker, from the file's start.

**Column selection, decided and built (2026-12-23).** It's a cursor on each
line of a block, so everything that works with several cursors works with it.

- **Alt+drag** or a drag with the **middle button** (some desktops move windows
  with the first); **Alt+Shift+arrows**, PageUp and PageDown grow it from the
  cursor. Alt+click still adds a cursor.
- Lines that end before the block have no cursor, and typing leaves them alone.
  The block's corner can be where there's no text.
- **Copied and pasted at one cursor, it goes in as a block**: its lines below
  each other at that column. Spaces fill up what's too short, and lines are
  added at the file's end. It's one undo step. With several cursors, each gets a
  line, if there are as many. Osmium knows a block by the text it copied last;
  any other text is pasted as usual.

In a 30 MB file, typing a bracket or Enter takes well under a millisecond.

### 8.6 Minimap and scrollbar

**Decided and built (2026-12-23).** At the right of each file's text
(`editor/Overview.h`).

- **The minimap** draws each word as a bar in its color: a line is 2 logical
  pixels high, a column 1 wide, and 100 columns are shown. It has a frame around
  what's in view, and shows selections and what was found.
- **A file that doesn't fit moves along**, so the lines always have the same
  size, and the end is reached when the text's is. Only the lines in it are read,
  so the file's length doesn't matter.
- **The scrollbar** is for the whole file, with marks for the cursor and for what
  was found. It's there without the minimap, too.
- Both are dragged by the frame or the thumb; a click elsewhere goes there first.
- **On by default**; `editor.minimap` or "Show or Hide Minimap" (Ctrl+K Ctrl+M)
  turn it off. The command counts for all windows, until Osmium ends or the
  settings are saved. A pane where less than 60 columns were left for text has
  none.

Everything is plain rectangles, made anew for each frame: about 2,000 of them
for 400 lines, in 0.3 ms (measured in a release build), also in a file of
400,000 lines.

## 9. Plugins

### 9.1 Requirements

From the owner:

- A plugin should not be able to crash the editor, if that can be
  avoided.
- Plugins should run as fast as possible.
- Preferably, a plugin is written once and runs on every platform without
  being compiled (or recompiled) per platform. That's a preference, not a
  hard requirement, and it trades against speed: the aim is a happy
  medium.
- WebAssembly is not an option.

Two separate questions follow from that: **where** plugin code runs
(isolation, §9.2) and **what** it's written in (§9.3).

### 9.2 Isolation: plugins run in a separate host process

Whatever the language, plugins are loaded by **`osmium-plugin-host`**,
a separate process, not by the editor:

- If a plugin crashes, it takes down the host, not the editor.
- **After a crash** (Decided 2026-12-26) the host is restarted as a language server
  is (§8.1): after 1, 2, then 4 seconds, and ten good minutes start the count again;
  the plugins get their open files again. If it keeps crashing, only the plugin that
  was running at the crash is turned off, with a notification that names it and has a
  button to turn it on again. If it can't be told which it was, the host stays off,
  with a Restart button.
- The editor **never waits** on a plugin, so a slow one never freezes the UI.
  **There's no time limit for an answer** (Decided 2026-12-26; before, every request
  was to have one): it may take as long as it needs, and is dropped once the user has
  moved on. Instead the editor asks the host now and then whether it's alive; no reply
  for 10 seconds counts as a crash.
- **The host has no copy of a file's text unless a plugin subscribes to it**
  (Decided 2026-12-25; before, it was to have one of every open file). Other
  plugins ask for the part they need. When a file is opened, its text only
  passes through a language's plugin to the server, and after that only the
  edits do. The editor gives positions in the form a server wants, as that
  needs the text.
- Plugin code runs at the full speed of its language inside the host. The
  only isolation cost is latency per message (tens of microseconds over a
  pipe or shared memory), which is fine for everything plugins do in v1.
- **Decided (2026-12-19):** one shared host for all plugins by default
  (the .NET runtime is loaded once); a plugin marked `isolated`
  (placeholder) gets a host of its own, so its crashes affect only
  itself. The C++ plugin, and later the C# one, run in the shared host
  (Decided 2026-12-26).

This is the model VS Code uses with its extension host. Because the
editor talks to the host only through a message protocol, the host
itself can be built around any language runtime, without changing the
editor.

### 9.3 Plugin language: .NET (C#)

**Decided (2026-12-19): plugins are written in C# and run on .NET, in the
out-of-process host, with an optional native tier for later.** The
options that were considered are kept below for the record.

Write-once-run-everywhere without WebAssembly means a portable form of
code run by a VM, ideally one with a JIT so it gets close to native speed.

| Option | Write once, run anywhere | Speed | Memory (host) | Size / dependency | Notes |
|---|---|---|---|---|---|
| **Native C ABI** | No: compiled per platform | Native | ~1–5 MB | None | Any language with a C FFI (C, C++, Rust, Zig, the owner's language later) |
| **Lua 5.4** (MIT) | Yes (source) | Interpreted: fine for event handlers, slow for heavy loops | ~1–3 MB | ~300 KB of C, easy to embed and read | Small, simple, and a well-known embedding API |
| **LuaJIT** (MIT) | Yes (source) | JIT: close to native for most code; very fast FFI to C | ~2–5 MB | ~1 MB, C + assembly per CPU | Lua 5.1 dialect; distributed as rolling releases rather than versions; JIT on x64 and ARM64 (incl. macOS) |
| **.NET / C#** (MIT) | Yes (compiled IL) | JIT with tiered compilation: close to native | ~30–60 MB | The .NET runtime, installed or bundled (tens of MB) | The owner already uses C# (Crucible), and C# is one of Osmium's own target languages. Startup of the host ~100–200 ms, off the editor's critical path |
| **QuickJS** (MIT) | Yes (source) | Interpreted, slower than LuaJIT | ~2–5 MB | ~1 MB of C | JavaScript |
| **The owner's language** | Depends on its design (needs a portable bytecode/VM, or a native C FFI) | Depends | Depends | None external | The long-term ideal; not available for v1 |

Whatever is chosen, the editor-side protocol stays the same, and a
**native C ABI tier can exist alongside** a portable language, for the
rare plugin that needs native speed and is willing to ship per-platform
binaries.

**Why .NET.** C# is one of the owner's most-used languages and one of
Osmium's own target languages. Plugins are compiled once to IL and run on
every platform, and tiered JIT compilation brings them close to native
speed. Lightweight editors rarely use .NET, mostly for reasons that don't
apply here. .NET was Windows-only when most of them chose a plugin
language. Embedding its runtime in C++ is harder than embedding Lua, and
the out-of-process design means we don't embed it. And a broad audience
would have to install a large runtime, while this is a personal editor
whose owner has .NET installed anyway. IDEs often use managed runtimes:
Visual Studio (whose newer extension model runs .NET extensions out of
process, as here), Rider/ReSharper, and the JVM-based IDEs.

**How it works.**
- `osmium-plugin-host` is an ordinary **C# console application**, started
  by the editor as a child process and connected over a pipe (§9.4). The
  editor never hosts the .NET runtime itself, so the editor stays pure
  C++ and the host is plain C#, debuggable with normal .NET tools.
- **A plugin is started when it's needed** (Decided 2026-12-26): when a file of its
  language is opened, one of its commands is run, or an event it asked for happens.
  Until then the host doesn't run and takes no memory. Its memory (roughly 20–60 MB)
  is counted against the host process, not the editor's budget in §1.
- Each plugin is loaded into its own **collectible
  `AssemblyLoadContext`**, so it can be unloaded and reloaded (hot reload
  during plugin development) without restarting the host.
- The host runs on the JIT, not NativeAOT: NativeAOT can't load plugin
  assemblies at run time.
- Plugin authors reference a small API assembly, **`Osmium.Plugins`**, that wraps the
  messages in ordinary C# types and events. Both names are decided (2026-12-26).
- **Made for .NET 10** (LTS, supported until November 2028), and may run on a newer
  version if 10 isn't there (Decided 2026-12-25). Tried on Linux: a program built for
  10 ran on 11.
- **If .NET is missing or too old** (Decided 2026-12-26), a notification says so when a
  plugin is first needed, and what doesn't work without it; the Plugins panel says it
  too. On Linux it shows the system's own command, such as
  `sudo pacman -S dotnet-runtime`, with a button that copies it. The package is
  `dotnet-runtime` on Arch, `dotnet-runtime-10.0` on Ubuntu, Debian and Red Hat's
  systems; elsewhere it only says what's needed from the package manager. On Windows a
  button opens Microsoft's download page. For macOS it's asked when that comes.

**Native tier (later).** The editor-side protocol doesn't care what
language the host is written in. A native host loading C-ABI shared
libraries can be added later, for plugins that need native speed and are
willing to ship per-platform binaries. This is also the route for plugins
written in the owner's own language, which compiles to native code
through LLVM and so can't run on .NET directly.

### 9.4 IPC

**Decided (2026-12-26): JSON-RPC for everything**, framed as in LSP, over the host's
standard input and output. (Proposed before: a binary format.) It's the format languages
use anyway, and can be read in a log. Measured with a small .NET program on Linux: 0.02 ms
there and back for a usual message, 1 ms for 1,000 suggestions (59 KB). Messages are
versioned; the editor and the host check the version when they connect.

### 9.5 What plugins can do in v1

- Register commands (listed in the palette) and default keybindings.
- Read documents; propose edits (applied by the editor as one undo step).
- Add decorations (highlights, underlines, inline text, gutter icons) and
  diagnostics.
- Add status-bar items and show notifications.
- Contribute languages: lexers, language configuration, server commands.
- Subscribe to events (open, save, change, cursor move, ...).

Plugins can't draw arbitrary UI in v1. Plugin panels (with a declarative
widget description sent over IPC) come later.

**Language support goes entirely into plugins** (Decided 2026-12-25). It's in the
editor so far (§8.1); this replaces that:

- The connection to a language server, and everything that's special to one server
  or language, is a plugin's: for C++ and C# too. A plugin can also support a
  language without a server.
- What's drawn and how it's used stays in the editor: lists, boxes, panels, typing a
  new name.
- What servers have in common is a library, so that a language with an ordinary server
  still needs only its file (§8.4).
- That the .NET runtime is needed for it is accepted.
- **To the editor, a language plugin looks like a language server**: they talk in LSP,
  with messages of our own where LSP has none (whether a name is local, for example).
  The plugin passes messages on, changes them, or answers itself.
- **All of M10 is built before the rest of M6**, not only what languages need.
- **C++ moves once its plugin does all the editor does today**: until then the built-in
  way stays, then its code is deleted. The rest of the C++ features follow (§5.1, and
  marking the uses of a name, dimming inactive code, switching between header and
  source, call and type hierarchy), built in one step.

**Details of these** (Decided 2026-12-26):

- **Where they are:** each is a folder in `~/.local/share/osmium/plugins`, on Windows
  `%LOCALAPPDATA%\osmium\plugins`. Those that come with Osmium lie next to the program.
  A project can't bring any.
- **`plugin.json`** in that folder says what a plugin adds: its commands, keys, languages
  and settings. Osmium reads it without starting .NET.
- **Permission:** plugins can do whatever a program can, as .NET can't fence them in. So
  one that's new in the folder stays off until it's allowed in a notification, once.
  Those that come with Osmium don't ask.
- **The Plugins panel** (Ctrl+Shift+X, the View menu, the palette) is a list with a row
  for each plugin: name, version, state. The selected row unfolds: description, author,
  folder, last error, and buttons to turn it on or off, reload it and open its folder.
- **Hot reload:** "Add folder..." in the panel adds a plugin's build folder as one under
  development. That one is reloaded whenever a build changes it, others by a command.
- **Keys:** a plugin gives way. Osmium's keys and the user's count first, then those of the
  plugin that was allowed first. The panel says which key a plugin didn't get, and what
  has it.
- **Settings** are in `settings.json` under the plugin's name, checked like the others;
  the plugin is told of changes.
- **Icons beside a line** are the plugin's own images, SVG or PNG. SVG is read by our own
  reader (§10.5), extended where usual icons need it; what it can't draw is reported to
  the author. PNG is read by SDL (`SDL_LoadPNG`, in 3.4), so there's no new dependency;
  damaged or very large ones are refused. Parts with `currentColor` get the color of the
  theme that the plugin names.
- **What a plugin writes** goes to Osmium's own log, with the plugin's name before it.
- **Tests:** xUnit for the C# code (§4), and doctest with the real host.
- **The example plugin** highlights TODO and FIXME in files, with an icon beside the line,
  a count in the status line, and a command that goes to the next one. It comes with
  Osmium, but is off until it's turned on in the panel.

**Details of the first part** (Decided 2026-12-26, built the same day):

- **Code of a plugin**, as in Crucible: a class derived from `Plugin`, with
  `Start(Editor editor)`, which says what each command runs
  (`editor.Commands.Add("hello.greet", Greet)`), and `Stop()`, which can be left out.
- **A plugin is known by its folder's name**, and its commands begin with it. Its display
  name can be another.
- **`plugin.json`** (comments allowed): `name`, `version`, `author`, `description`,
  `api` (the number of the plugin interface, 1 now), `assembly` (the file with its code),
  and `commands`: for each name its `title` and, if wanted, `keys` and `context`, which
  mean what they do in `keys.json`. A mistake gives a notification with the line, and the
  plugin stays off. An unknown field is only logged, so that a plugin made for a newer
  Osmium can still run; but one with a higher `api` stays off, with a notification.
- **The palette** shows such a command as "Hello: Say Hello". A notification from a plugin
  begins with its name too.
- **The plugins folder is watched**: one that's added or removed is noticed at once.
- **Permission:** `The plugin "Hello" is new. Plugins can do anything a program can, such as
  reading and changing your files. Allow only what you trust.` with Allow and Don't Allow.
  Closing it asks again at the next start. A plugin that's changed later isn't asked about
  again. What was allowed is in `plugins.json` in the state folder (§10.7).
- **`plugins.restart`** ("Restart Plugins", Ctrl+K Ctrl+Shift+X) restarts the host, also
  after it was given up.
- **Texts:** `The plugin "Hello" has crashed 4 times, so it's turned off. The log says more.`
  (Turn On); `Plugins have crashed 4 times, so they aren't started again. The log says more.`
  (Restart); `The plugin "Hello" needs .NET 10 or newer, which wasn't found. Install it with:
  sudo pacman -S dotnet-runtime then choose Restart.` (Copy Command, Restart), on Windows
  `... Install it, then choose Restart.` (Download Page, Restart).
- **A command that fails** (an exception the plugin doesn't handle) gives a notification
  with the message; the whole error is logged, and the host goes on.
- **A stuck plugin:** the host also checks each plugin. If one hasn't let anything else of
  its own run for 10 seconds: `The plugin "Hello" doesn't respond.`, with a Restart button.
  Nothing is ended by itself, as it may be long work.
- **A plugin turned off for crashing** stays off until it's turned on, also after Osmium
  is restarted.
- **A command that a crash interrupts** isn't run again: `"Hello: Say Hello" was
  interrupted, as plugins have crashed. They are being restarted.` A crash while no command
  runs is silent at first.
- **A plugin that can't be started** goes off until Restart Plugins, and its commands
  with it: `The plugin "Hello" couldn't be started: Hello.dll wasn't found.` (Restart).
- **Folder names** may have letters, digits and "-", but not be what one of Osmium's own
  commands begins with (`file`, `edit`, ...). Otherwise the plugin stays off, with a
  notification that says why.
- **The plugins folder is made** when Osmium starts, if it isn't there. A changed
  `plugin.json` is read again at once, but code that's running stays until Restart Plugins.
- **In `keys.json`** an unknown command is a mistake only if it begins like one of Osmium's
  own. Others are taken for a plugin's, do nothing, and are logged.
- **On Debian** there's no command to copy, as its own sources don't have .NET: a button
  "Installation Guide" opens Microsoft's page for it. Elsewhere, where the package isn't
  known: `Install it with your package manager, then choose Restart.`
- **For authors:** `await editor.Notify(text)`, `await editor.NotifyError(text)`,
  `editor.Log.Info/Warning/Error(text)`; what's written to the console is logged too.
  A command can also be a method without `await`.
- **One plugin's code runs one part at a time**, so it needs no locks: while one part waits
  with `await`, the next may run. Different plugins run side by side, and heavy work goes to
  other threads with `Task.Run`. Measured: 0.0006 ms a call instead of 0.0002; four parts
  that compute take 146 ms instead of 36, but 37 with `Task.Run`.
- **In the repository:** `src/plugins/Osmium.Plugins` (the library),
  `src/plugins/osmium-plugin-host`, `plugins/` for those that come with Osmium,
  `tests/plugins`. The C# style is Crucible's (its `.editorconfig`; warnings are errors).

How the first part is built: the editor's side is in `src/editor`: `PluginDescription`
(reads `plugin.json`), `PluginHost` (the process and its messages, which are listed in
`Host.cs`), `Plugins` (permission, starting, crashes) and `DotNetAdvice`. The host is asked
whether it's alive only while an answer is awaited, so an idle Osmium stays idle. CMake
builds the C# projects (`cmake/OsmiumDotNet.cmake`); without the .NET SDK, Osmium is built
without plugins. `tests/plugins/hello` is a plugin to try things with. Measured on Linux in
a release build: the host answers after 32 ms and the first plugin runs after 40 ms, with
10 MB of its own memory (32 MB with the files of .NET that it maps).

**Details of the second part** (Decided 2026-12-26, built the same day):

- **The panel** starts at the left, beside Files. "Add folder..." is a button above the list
  (key A, and in the palette) that opens the system's folder dialog.
- **States:** "New" (not allowed yet), "Off", "On" (allowed, not needed yet), "Running", and
  "Error" in red (crashed, can't start, a mistake in `plugin.json`, .NET missing).
- **Keys:** Up and Down select, Enter or Right unfolds, Left folds, Space turns a plugin on or
  off, R reloads it, O opens its folder, S opens `settings.json`, Escape goes back to the text.
  The buttons are for the mouse. The commands: `plugins.toggle`, `plugins.addFolder`,
  `plugins.turnOnOff`, `plugins.reload`, `plugins.openFolder`, `plugins.settings`,
  `plugins.remove`, `plugins.leave`, and the shared `results.` ones for moving and unfolding.
- **The unfolded row** has first the description, author, folder, "In development", the
  reload, the last error, the keys it didn't get (`Ctrl+P is taken by Go to File, so "Fail"
  has no key.`) and the settings, then the buttons. The state is at the right of the row.
- **Buttons of a new or broken plugin** are those of its notification: Allow and Don't Allow;
  Turn On after crashes; Restart if it couldn't be started; Copy Command (or Download Page)
  and Restart if .NET is missing.
- **Turning a running plugin off** stops it at once: `Stop()` runs, its commands and keys go,
  its code is unloaded. What it's in the middle of is told to stop, and isn't waited for.
- **A plugin in development** is added by its build folder. As that's called "debug", say,
  `plugin.json` has a field `id` for it; for an installed plugin the folder's name counts, and
  a different `id` is a mistake. Adding it is allowing it.
- **The same name twice:** the one that was there first stays. Adding is refused: `The folder
  can't be added: there's already a plugin called "hello".` (or `it has no plugin.json`, `its
  plugin.json has no "id"`). One that's installed later: `The plugin "Hello" stays off: one in
  development has the same name.`
- **Reloading by itself** comes once nothing in the build folder has changed for half a second,
  and only if `plugin.json` and the assembly are there; until then the old code runs on. If
  they're gone, the row stays, as "Error": `Its folder has no plugin.json`.
- **A reloaded plugin** that was running is started again at once. Others wait until they're
  needed.
- **Removing** (Delete, or a button): one in development is taken off the list, and its files
  stay. An installed one's folder goes to the trash, after a question. Those that come with
  Osmium can only be turned off. `Move the plugin "Hello" to the Trash?` (Move to Trash,
  Cancel); where there's no trash, the question of the Files panel. Its permission is
  forgotten, its lines in `settings.json` stay.
- **All buttons:** On and Running: Turn Off, Reload. Off: Turn On. New: Allow, Don't Allow.
  Crashed too often: Turn On. Couldn't be started: Restart, Turn Off. .NET missing: Copy
  Command (or the page), Restart, Turn Off. A mistake in `plugin.json`: Reload. Then for
  all: Open Folder, Settings (if it has any), Remove. The keys do what these buttons do.
- **For authors:** `editor.Stopping`, a `CancellationToken` that's cancelled when the plugin
  is turned off or reloaded, or Osmium ends. `editor.Settings.Changed += names => ...` gets
  the names. `Get` takes `string`, `bool`, `int`, `double` and `IReadOnlyList<string>`, and
  throws if the name isn't in `plugin.json`.
- **Also** (built without asking, approved afterwards): only one plugin is unfolded at a time;
  "Reloaded at" also comes after R; old code gets one second to stop before the new starts;
  `Get<int>` rounds; mistakes in settings are worded like those in Osmium's own.
- **From the palette,** a command about one plugin shows the panel and acts at once on the row
  that's selected in it.
- **After a build,** a plugin that couldn't be started is tried again. One that was turned off
  for crashing stays off.
- **If a plugin fails** when it's told of changed settings: `The plugin "Hello" failed to apply
  its changed settings: ...`, and the whole error is logged.
- **A key it didn't get** is shown also if the user gave the command another: `Ctrl+P is taken
  by Quick Open.`
- **The number `api`** stays 1 until there's a version that others can install.
- **An empty list** says `No plugins. They go in ~/.local/share/osmium/plugins.`
- **After a reload by itself** the unfolded row says "Reloaded at 14:03", and the log too. A
  notification comes only if it fails.
- **Settings** in `plugin.json`: `"settings": { "hello.greeting": { "default": "Hello!",
  "description": "What it says." } }`. The default gives the type: text, number, true or
  false, or a list of texts. Optional: `choices` for texts, `minimum` and `maximum` for
  numbers, and `"projects": true` if a project may set it; else that gives a message.
- **The unfolded row lists the settings**, with description and value, and has a "Settings"
  button. They're changed in the file.
- **For authors:** `editor.Settings.Get<string>("hello.greeting")` gives the value without
  waiting; the event `editor.Settings.Changed` says which have changed.
- **An unknown setting** is only logged if it belongs to no plugin that's there. If the plugin
  is there and has no such setting, it's a mistake, with a message and the line.

How the second part is built: `PluginsView` is the panel, and shows what `Plugins::list()`
says. `plugins.json` also has the folders of plugins in development. A build is noticed by
the names, sizes and times of the files in its folder. A plugin's old code gets a second to
stop before the new one starts. Settings are checked in `Settings.cpp` (`readPluginSettings`)
once it's known which plugins there are. That stopped code is really unloaded has a test.

**How it's built** (Decided 2026-12-26: in parts, with a stop after each to try it and to
ask what's open for the next). The parts:

1. **The host:** the C# projects in the build, starting and ending it, messages,
   `plugin.json`, commands and keys, notifications, permission, the log, crashes and hangs,
   missing .NET.
2. **The panel:** turning plugins on and off, settings, reloading, hot reload.
3. **Files:** reading and subscribing to texts, events, edits, highlights, icons, text in a
   line, status items; the TODO plugin.
4. **Languages:** the library for language servers, and the C++ plugin until it does all the
   editor does now. Then it takes over, and the built-in code goes.

### 9.6 API stability

The plugin API is versioned from day one. New functions and messages are
appended; existing ones never change meaning. Before 1.0 the API may
break between minor versions.

## 10. User interface

### 10.1 UI toolkit

Our own, built on the `render` and `text` modules.

**Decided (2026-12-19): retained mode.** A persistent tree of widgets
with layout and dirty tracking. Only what changed is laid out and
redrawn, and frames still happen only on events. A retained tree also
makes screen-reader support (R4) much easier later, since the platform
accessibility APIs expect a persistent tree.

**Decided (2026-12-21), layout: rows and columns.** A container stacks its
children along one direction; each child has a fixed size, its natural
size, or a share of what's left.

**Decided (2026-12-21), events: the target first, then up.** The widget
under the mouse, or the one with the keyboard focus, gets an event first;
if it doesn't handle it, its parent gets it, and so on up the tree.

**Decided (2026-12-21), first pieces (built):** a `Widget` base that owns
its children, reports its natural size, draws itself and handles events; a
`Box` for rows and columns; a `Tree` per window, which holds the keyboard
focus, keeps a drag with the widget it started in, and lays out and draws
only when asked to. Widgets are added when something needs them: so far the
text view, the status line and the tab bar. The `ui` library links
neither SDL nor Slag, so layout and routing are unit tested.

### 10.2 Settings and themes

- User settings, project settings and defaults, layered: the project's go
  on top of the user's.
- **Project settings, decided and built (2026-12-22):**
  `.osmium/settings.json` in the opened folder. It may only have settings
  about **editing** (so far `editor.tabWidth` and `editor.insertSpaces`); the theme, fonts and window
  stay the user's, and a project that sets them gets a message.
  `project.settings` (Ctrl+K Ctrl+,) opens the file, and makes it if it's
  missing. Saved in Osmium, it applies at once; changed by another program,
  when the folder is opened again.
- **Decided (2026-12-19):** **JSON with comments** (and trailing
  commas), sharing the JSON parser needed for LSP and DAP.
- **Commands and shortcuts, decided (2026-12-21):** everything Osmium can
  be told to do is a **command with a name** ("edit.undo"), and shortcuts
  are bound to names. A command is routed **like an event**: the focused
  widget is asked first, then its parents, then the app. A binding may
  name a **context** ("editor"), and then applies only while the focus is
  there; the nearest context wins, and the user's bindings come before the
  built-in ones. Shortcuts may be **sequences** ("Ctrl+K Ctrl+S"); the
  status line shows the keys so far.
- The user's shortcuts are in `keys.json` in the configuration folder
  (`$XDG_CONFIG_HOME/osmium`, usually `~/.config/osmium`; `%APPDATA%\osmium`
  on Windows). `keys.edit` (Ctrl+K Ctrl+S) opens it, and saving it in
  Osmium applies it. A binding with a mistake is skipped and reported
  with its line; the others still count.
- **Command palette, decided (2026-12-21):** Ctrl+Shift+P. It's an
  **overlay**: the widget tree keeps a list of overlays above the normal
  layout, drawn last and offered the mouse first; closing one gives the
  focus back. Matching is **fuzzy** (the typed letters in order, word
  starts and runs ranking higher), and M4's file finder will share the
  matcher. Commands run from the palette come first until Osmium closes.
  The one-line **text field** is a `Buffer` limited to one line. Contexts
  are now "editor", "field", "palette", "menu", "tree", "naming", "find",
  "replace", "search" and "results".
- Themes are settings files of the same format. Light and dark ship
  built-in.
- **Settings and themes, decided (2026-12-21):** a theme names its colors
  **by role** ("background", "accent"), shared by every part of the
  window. A user's theme is `themes/<name>.json` in the configuration
  folder; it starts from a built-in **base** and gives only what it
  changes. The "theme" setting is **"system"** by default: the desktop's
  light or dark, with a theme to use for each. Both are "desktop" unless
  changed: the desktop's own colors (§10.5), or Osmium's "light" and "dark"
  where it has none. `settings.json` holds the
  user's settings; the workspace layer comes with M4. Built: font size,
  line height, tab width, caret blinking, themes, fonts (§4.1). Files apply when saved
  in Osmium; one that isn't valid JSON changes nothing. `settings.edit`
  (Ctrl+,) and `theme.edit` (Ctrl+K Ctrl+T) open them, first making ones
  that list every default.

**Zoom, decided and built (2026-12-23).** It comes on top of the settings,
which it doesn't change.

- **Everything**: Ctrl+= and Ctrl+-. It multiplies the display's scale for
  all widgets, so text, tabs, menus, panels and the title bar grow together.
- **Only the files' text**: Ctrl+K Ctrl+= and Ctrl+K Ctrl+-, or **Ctrl+wheel**
  over a file.
- Ctrl+0 brings both back to 100%. The steps go from 50% to 300%.
- It's the same in all windows, and remembered in the state folder
  (`zoom.json`, §10.7), whatever folder is open.
- A changed size means new glyph images. If the atlas has more than four
  pages (4 MB) by then, it starts over, so going through many sizes doesn't
  fill the memory.

### 10.3 Rendering

**Decided (2026-12-19): full redraw, with geometry cached by the UI.**

- A frame is drawn only when something changed (input, caret blink, an
  animation, new data). Otherwise the main thread sleeps.
- Each frame redraws the **whole window**. The retained UI (§10.1) keeps
  each widget's quads and rebuilds them only for widgets marked dirty, so
  the CPU work is proportional to what changed. The GPU cost of a full
  redraw is small (a 4K screen of text is ~30k quads, ~1 MB of instance
  data). Redrawing only damaged regions was rejected: Slag's swapchain
  images don't keep their contents, so it would need an offscreen copy of
  the window and region tracking.
- **One pipeline draws instanced quads.** Each instance carries its
  rectangle, texture coordinates, color, clip rectangle, and a kind
  (solid, glyph, image, rounded rectangle; placeholders). Textures,
  including glyph atlases, are found through Slag's bindless resource
  heap by index, so one or a few draw calls cover a frame.
- **Latency:** FIFO present mode (vsync), 2 swapchain images, and a
  maximum frame latency of 1 where the device supports it (Slag's
  `frameLatency` capability), so a keypress shows up in the next frame.
- How the glyph atlas is filled is the subject of §10.4.
- **Quad pipeline details. Decided (2026-12-19):**
  - Instance data is a **structured buffer in Slag's resource heap**,
    indexed by `SV_InstanceID`; corners come from `SV_VertexID`. No vertex
    buffers or input layout. One `draw(6, quadCount)` per frame.
  - Each quad is **32 bytes, packed** (`render::Quad`, `src/render/Quad.h`):
    position and size in signed/unsigned 16-bit quarter pixels, UVs as
    16-bit normalized, RGBA8 color, a 16-bit texture slot, a 16-bit
    **index into a per-frame clip-rectangle table** (a second structured
    buffer; 0 = no clip), kind, corner radius, reserved bytes.
  - Coordinates are pixels, origin top-left; the viewport size comes in
    push constants. Alpha is **premultiplied**. Edges and rounded corners
    are anti-aliased with a signed distance in the pixel shader.
  - Per-frame instance data lives in Upload memory, one buffer set per
    frame in flight, doubled when too small and never shrunk.
- Shaders are written in Slang, compiled at build time with Slag's
  `slag_add_shader`, and **embedded in the executable** as byte arrays
  (`cmake/EmbedShader.cmake`), so there are no shader files to ship.
- **Color space** (decided 2026-12-19): **sRGB blending** is the default:
  colors are authored and blended as sRGB values, as in browsers and most
  toolkits, so translucent theme colors look as designed. Linear blending
  stays available behind `render::BlendSpace` (`--linear`, and L in
  textlab); in the comparison the owner saw a difference but found both
  fine.
- Per-monitor DPI: handled by the glyph approach chosen in §10.4.

### 10.4 Text rendering evaluation (MSDF first) **[Decided: coverage]**

**Result (2026-12-19):** in textlab the owner could not tell MSDF and
coverage apart, at any size, in either blend space or density. Osmium
uses **our own coverage rasterizer** (4 subpixel steps, glyphs cached per
size in an R8 atlas): it generates a glyph about 200x faster (2 µs against
about 490 µs), is simpler, has no MSDF corner artifacts, and makes large
fallback fonts cheap to fill in on demand; GPU cost was about the same
(8-10 µs per 1,000 glyphs). The MSDF code (Msdf, Overlaps, Polynomial,
the DistanceField quad kind) is **kept, unused**, with its tests and in
textlab, in case smooth zoom or a minimap wants it later. Shaping is
still open (below).


The owner wants to evaluate **MSDF** (multi-channel signed distance
fields) before committing to FreeType and HarfBuzz. Text rendering breaks
down into three separate problems, and MSDF only answers one of them:

| Problem | What it means | Options |
|---|---|---|
| **1. Reading the font** | Parse the font file: map characters to glyphs (`cmap`), get advances (`hmtx`), get glyph outlines (`glyf` for TrueType, `CFF`/`CFF2` for OpenType-CFF) | FreeType; HarfBuzz (it can draw outlines too, through its `hb-draw` API); or our own parser |
| **2. Shaping** | Turn a run of characters into positioned glyphs: ligatures (`->` in Fira Code), combining accents, kerning, right-to-left and complex scripts | HarfBuzz; or our own simple shaper (one character → one glyph, plus optional ligatures read from the font's `GSUB` table) |
| **3. Rasterizing** | Turn outlines into pixels on screen | FreeType (coverage, with hinting); our own coverage rasterizer; **MSDF** (msdfgen, or our own generator), rendered by a shader |

**What MSDF offers.** One atlas, generated once per font, serves every size
and DPI: zooming, scaling and per-monitor DPI changes cost nothing, and
corners stay sharp at large sizes. The shader that draws it is small.

**What to check.** Distance fields store a smoothed shape. At typical code
sizes (11–16 px on a ~96 DPI display) text can look softer than hinted,
coverage-rasterized text, with thin strokes and small details (the dot in
`i`, the gaps in `e`) losing contrast. On high-DPI displays the difference
mostly disappears. Color emoji (bitmap or layered color fonts) can't be
MSDF and need a plain bitmap path regardless.

**Evaluation (spike, before M1 closes).**
1. A minimal font reader of our own: `cmap`, `hmtx`, `glyf` outlines
   (TrueType only to start). This is needed by every no-FreeType option,
   and it's a contained, well-documented piece of learning.
   **Decided (2026-12-19):** the reader reads the whole file into
   memory, parses the table directory and the small tables (`head`,
   `hhea`, `maxp`, `hmtx`, `cmap`) up front, and decodes a glyph's
   outline only when asked. Outlines stay in TrueType's native form,
   contours of lines and quadratic Béziers. CFF (cubic) fonts come later.
2. Render the same screen of code two ways, side by side, at 11, 13, 16
   and 24 px, and at 1× and 2× scale. **Decided (2026-12-19):** both
   are our own, with no third-party code even in the comparison tool:
   - (a) MSDF, from **our own MSDF generator**,
   - (b) our own exact-coverage rasterizer at the target pixel size (no
     hinting).
   There's no FreeType reference. The owner's other editors serve as
   the visual baseline. A bug in our MSDF generator would make MSDF look
   worse than it is, so its output is checked against the outlines
   before the comparison is judged.
   **Decided (2026-12-19), the comparison tool:**
   - It is a separate executable, `tools/textlab`, linking `osmium_text`
     and `osmium_render`. Both glyph generators live in `osmium_text`, so
     the editor can use whichever wins.
   - Glyphs keep **fractional (subpixel) positions**. Coverage glyphs are
     rasterized at 4 horizontal offsets (quarter pixels, matching the quad
     format). MSDF needs nothing extra.
   - The MSDF generator produces **MTSDF**: three MSDF channels plus a true
     signed distance in alpha, in one RGBA8 texture.
   - **Glyph atlas (2026-12-19):** a **skyline** packer places glyph
     images in atlas pages; when a page is full, **another page** is added
     (quads already name their texture slot, so drawing is unaffected).
     One atlas per format: R8 for coverage, RGBA8 for MTSDF; 1024² pages,
     1 texel of padding. The **ASCII glyphs are generated at startup**,
     the rest on first use. The MSDF shader gets its screen-pixel scale
     **from derivatives** (`fwidth`) of the texture coordinates. The CPU
     side (packer, pages, caches) is in `text`; `render` offers generic
     textures that can be created and partly updated. No eviction yet.
   - **textlab tools (2026-12-19):** a **magnifier that follows the
     mouse** (the frame is drawn into an offscreen texture, copied to the
     swapchain image, and part of it drawn enlarged on top, nearest-texel;
     verified pixel-exact in both blend spaces), and measurements printed
     to the **console**: generation time and atlas memory on fresh caches,
     and GPU draw time per method from timestamps (average of 90 frames,
     with a clear-only baseline). Keys: F swap sides, L blend space, D 1x/2x
     density, M magnifier, -/= zoom, T measure; `--measure` measures once
     and quits.
   - **Overlapping contours (2026-12-19):** the MSDF generator first
     **removes overlaps** (`text/Overlaps.h`): it finds where edges cross
     by subdivision, splits them there, keeps only pieces on the ink's
     boundary, and relinks them into contours. If that fails (edges lying
     exactly on top of each other), the outline is used unchanged.
   - The view is side by side, plus a key that flips one pane between the
     methods in place. Keys cycle size, 1×/2× and blend space, and a
     magnifier helps close inspection.
3. Measure atlas memory, glyph generation time, and frame time for each.
4. The owner judges the visual quality on their own displays, and we
   record the result as a decision.

**Likely outcomes:** MSDF alone; coverage at small sizes with MSDF for
large or zoomed text (both built from the same outlines); or FreeType.
Shaping is decided separately: for a monospace code editor in
Latin-script languages, our own simple shaper may be enough, with
HarfBuzz reserved for when ligatures or complex scripts are wanted.

### 10.5 Windows, panes and tabs

**Decided (2026-12-21).** The whole design below is approved, and built in
the order at its end. One thing in it still needs the owner: whether to do
the optional last step. In short:

- Tabs can be **torn off** into windows of their own and dropped back, as
  in a web browser.
- A file can be open in **several tabs, each with its own carets** and
  scroll position.
- There is one **main window**, with the menu, the project browser and the
  other panels. Torn-off windows are **document windows**: tabs and panes
  only. (Changed 2026-12-22: panels are tabs, and can be put in any window;
  see §10.6.) Closing the main window **quits**, asking about every unsaved file
  first.
- Osmium draws its **own title bar**. In the main window it holds the menu,
  always visible; in a document window it holds the tabs. A setting brings
  back the system's title bar.

#### What it should do

- A window's area can be split into **panes**. Each pane has a row of tabs
  and shows the active one.
- A tab can be dragged:

  | Dropped on | Result |
  |---|---|
  | Its own tab bar | Moves to that place in the row |
  | Another pane's tab bar, in any window | Moves there, at that place |
  | The middle of a pane | Moves to that pane, last in the row |
  | An edge of a pane | Splits the pane on that side, with the tab in the new half |
  | Outside every Osmium window | Becomes a new window |

  Over a row of tabs, the tab follows the pointer along the row and the
  others slide aside to leave a gap where it would go (**asked for by the
  owner, 2026-12-22**; before, a line marked the place). Elsewhere its name
  follows the pointer, and the area it would fill is shaded. "An edge" is the nearest quarter of the text
  area. Where dropping it would change nothing (the middle of its own pane,
  or an edge there if it's the only tab), nothing is shown. Escape cancels
  the drag.
- Everything a drag does also has a command, so it works from the
  keyboard and the palette.
- A moved tab keeps its carets, selections, scroll position, undo history
  and unsaved changes. Nothing is loaded again.

#### The model

One process holds every window, so moving a tab only changes who owns it.
The model is GPU-free and has no widgets, so all of it can be unit tested;
the widgets are built from it.

```
Workspace
 ├─ files: OpenFile (Buffer: text, undo history, saved state)
 └─ windows: the main one, and any document windows
     └─ layout: a Split or a Pane
         ├─ Split: a direction, and children with their shares
         └─ Pane: its tabs in order, the active one, the recent order
             └─ Tab: which file, and a TextState
                                    (carets, selections, scroll position)
```

- **`Buffer` gives up its cursors.** They move to a new `TextState`, one
  for each tab. An edit is made through a `TextState`. The buffer then
  tells every other `TextState` on that file what was replaced, and their
  carets shift to stay on the same text; a caret inside deleted text goes
  to where it was. This is needed for one file in two panes, with or
  without tearing off.
- **Undo belongs to the file**, not to the tab: undoing in one
  pane undoes the latest change even if it was typed in another. The carets
  of the tab that asked for it go to the change; the others only shift.
  Typing in another tab ends the current undo group.
- **`FileSession` keeps files, loading and saving.** Which file is active,
  the recent order and switching move to the workspace, as they now belong
  to a pane.
- **A pane isn't tied to its window.** It never refers to one, so a tab, or
  later a whole pane, can move between windows.

#### Behaviour

- **Opening a file** opens it in the focused pane. If it's already open,
  its tab is shown instead: the one in the focused pane if there is one,
  else the most recent one, wherever it is. (As decided for tabs;
  splitting is how to get a second tab on a file.)
- **Splitting** shows the same file in the new pane, at the same place.
  A file chosen in the project browser opens in the main window's most
  recently used pane, unless it's open already.
- **Closing a tab** asks about unsaved changes only if it's the file's last
  tab in any window. **Closing a document window** asks only about files
  that are open nowhere else.
- **A pane whose last tab goes** closes, and its neighbours take its space.
  **A document window whose last tab goes** closes. The main window stays,
  on the start screen.
- **Ctrl+Tab** goes through the focused pane's tabs.
- **Arrangement:** any nesting of rows and columns. Dividers can be dragged,
  and a double click evens them out.
- **Document windows** can be split like the main one, and have a status
  line. Shortcuts and the command palette work in every window, so nothing
  in the menu is out of reach there.
- Settings, theme, shortcuts and recent commands are shared by all windows.

| Command | Shortcut |
|---|---|
| `pane.splitRight`, `pane.splitDown` | Ctrl+\\, Ctrl+K Ctrl+\\ |
| `pane.focusLeft`, `Right`, `Up`, `Down` | Ctrl+K, then an arrow |
| `tab.moveLeft`, `Right`, `Up`, `Down` (to the next pane, or a new one) | Ctrl+K, then Shift+arrow |
| `tab.toNewWindow` | Ctrl+K N |
| `tab.toNextWindow` (into its focused pane) | Ctrl+K Shift+N |
| `window.close` (in the main window: quit) | Ctrl+Shift+W |
| `menu.open` | F10 |

#### Title bars and the menu

```
Main window
┌──────────────────────────────────────────────────────────────┐
│ File  Edit  View  Go  Help        main.cpp - Osmium    ─ □ × │
├──────────────┬───────────────────────────────────────────────┤
│ Project      │ main.cpp ●  Buffer.h                          │
│ (M4)         │                                               │

Document window                        ... when it's split
┌────────────────────────────────────┐ ┌───────────────────────────────┐
│ Theme.h  Theme.cpp ●         ─ □ × │ │ Theme.h - Osmium        ─ □ × │
├────────────────────────────────────┤ ├───────────────┬───────────────┤
│                                    │ │ Theme.h       │ Theme.cpp ●   │
```

- **The menu** is made of the commands that exist already: each entry is a
  command's name, and shows its title and current shortcut. If the window
  is too narrow, it folds into one button. Its popups are overlays
  (§10.1), so they stay inside the window and scroll if they don't fit.
- **The empty part of a title bar** moves the window; a double click
  maximizes it, and a right click opens the system's window menu.
- **The setting** (`"window.titleBar": "osmium"` or
  `"system"`) applies at once. With the system's, the menu, or a document
  window's tabs, get a row of their own below it.

What SDL gives us on Wayland (tried on KWin 6.8.4): moving, resizing, the
window menu, and switching the system's title bar on and off. Two things
need care:

- **Clicks on the part that moves the window never reach us**, so neither
  does a double click. But the pointer leaves the window at the press and
  comes back at the release. After that, the title bar is an ordinary area
  for half a second, so the second press does arrive. A drag looks the same
  as a click, so a press held for over a quarter of a second doesn't count
  as one. One side effect: if the pointer stays perfectly still for more
  than half a second after a click, the next press doesn't move the window,
  as SDL only asks again when it moves.
- **Resizing** has to be grabbed inside the window, a few pixels along its
  edges, as there's nothing of ours outside it.

**What can come from the desktop's theme.** With our own title bar, the
desktop draws nothing around the window. What we could take from it on KDE:

| Part | Possible? | How |
|---|---|---|
| Title bar colors | Yes, easily | The `[WM]` colors in `kdeglobals` |
| Which buttons, and their order | Yes, easily | KDE writes them into GTK's settings |
| The buttons themselves | Yes, with some work | KDE exports the current theme's buttons as SVG files for GTK programs, one for each state (pointer over it, pressed, window inactive). They use a small part of SVG: paths, strokes, gradients. We'd write a reader for that part; no new dependency |
| The border | Only imitated | The app would have to read the theme's own files, which works for one kind of theme only (Aurorae), and draw the border inside its window |
| The glow or shadow outside | Not for now | SDL counts the whole surface as the window. KWin has a protocol for shadows, but we'd have to call it ourselves |

Our own simple buttons first, in the desktop's order, with the
colors of Osmium's theme and a thin border. Then, as a step of its own, a
setting that uses the desktop's buttons and title bar colors. For the
desktop's border and glow, there's the system's title bar.

**The desktop's colors and buttons, decided and built (2026-12-22):** on
KDE, by default, and for the **whole window**, not only the title bar.
They're a theme called "desktop"; naming another one in the settings turns
them off, buttons included. On other desktops and on Windows it's Osmium's
light or dark.

- **Colors** (`DesktopTheme`) come from the color scheme in `kdeglobals`:
  its View colors for the text, Window for panels, `[WM]` for the title
  bar. A theme has one text color for all of the window, and KDE has one
  for each kind of surface. So colors that wouldn't be readable together
  are moved closer to ones that are; selections, which KDE makes strong and
  gives a text color of their own, are toned down. Found text, hover and
  borders are mixed from others.
- **Buttons** (`ButtonImages`, `Svg`): the 24 files KDE exports to
  `gtk-3.0/assets`. KDE stretches each to a square, but the real size can be
  told from the scaling in the file. The reader knows what Aurorae themes
  and Breeze use. If a file is missing or has anything else in it, all
  buttons are the plain ones.
- **Changes** are followed at once: the folder watcher also watches those
  folders. The button order too.

**Round corners, decided and built (2026-12-22),** with our own title bar,
unless the window is maximized. `"window.cornerRadius"` is in logical
pixels: 6 by default, which is what KDE's Forge theme has, and 0 for
square ones.

- **On Wayland** we draw them. The window's swapchain is transparent, which
  Slag had to learn (`SwapchainDesc::transparent`, its ADR 0076). The last
  thing in a frame are four quads that take away what's outside the corners
  (`DrawList::roundCorners`), and the thin border follows them.
- **On Windows 11** the system does it, and draws the border: it only has
  one size, so there the setting only turns it off. Windows 10 stays square.
- **On X11** they stay square: SDL makes transparent windows only for OpenGL
  there. We'd have to find the right visual with libX11 ourselves.

#### What changes underneath

- **Rendering. Built (2026-12-22).** In two parts: `Renderer` is shared
  (device, pipelines, textures), and each window has a `WindowRenderer`
  (swapchain, frame buffers, waiting for frames). The glyph cache stays
  shared, so a glyph is made once however many windows show it. Each window
  is redrawn only when it changed. At 1280x800, a window's two swapchain
  images take about 8 MB of GPU memory.
- **A hidden window mustn't stop the others.** Every window is drawn from
  the main thread, so a wait for one holds up all. **Tested (2026-12-22)**
  with two windows, one of them minimized, moved to another desktop or
  covered. Nothing froze for good, so Slag's untimed
  `vkAcquireNextImageKHR` needs no change: `waitForNextFrame` always waited
  first. But the visible window can slow down badly:

  | Where | What happens | What helps |
  |---|---|---|
  | Wayland (KWin 6.8.4) | Each wait for a hidden window takes 0.3 s: the other falls from 57 to 4 frames a second. Merely covered: no effect | Not drawing a window while SDL says it's occluded, and a short time limit (50 ms tried): 53 to 60 |
  | X11 (XWayland) | No effect | |
  | Windows | `waitForNextFrame` also waits for the last frame to be shown, up to 4 refreshes. With two windows it often used all of them, hidden or not: 11 to 20 frames a second | Not calling it there: steady at 60 (but see below). Not drawing minimized windows |

  On Windows a short time limit makes it worse: if it runs out after the
  system's "ready" signal was taken, that signal is lost and the window
  stops updating.

  **Input to screen, measured (2026-12-22)**, in ms from taking in the input
  to the frame being shown (median), on the Windows PC at 60 Hz:

  | Waiting for | One key | Scrolling | Two windows moving |
  |---|---|---|---|
  | Slag's `waitForNextFrame` | 24 to 33 | 16 | 33, at 12 frames a second |
  | Nothing | 26 to 27 | 49 | 49 |
  | Only the system's "ready" signal (through `slag::d3d12::native`) | 25 to 27 | 16 | 16 |

  The last keeps 60 frames a second in all cases. On Linux (KWin without a
  screen) Slag's wait gives 17 at 60 Hz and 7 at 144 Hz while scrolling.
  These count from *after* the wait. Osmium builds its frame *before* it,
  which adds one refresh: 32 rather than 16 on Windows, 14 rather than 7 at
  144 Hz.

  **Decided and built (2026-12-22):** wait first
  (`WindowRenderer::waitForFrame`), then take in the newest input, then draw.
  On Windows, wait for the "ready" signal only. A wait lasts 50 ms at most (4
  since there can be several windows), then events are handled and it's tried
  again; after a second a frame is drawn regardless. A window known to be
  hidden isn't drawn. Osmium itself, one window, before and after, with input
  arriving all the time:

  | | Before | After |
  |---|---|---|
  | Linux, 144 Hz (KWin without a screen) | 14 ms | 7.5 ms |
  | Linux, 60 Hz (the same) | 34 ms | 17 ms |
  | Windows, 60 Hz | 83 to 116 ms, 12 to 22 frames a second | 18 ms, 60 frames a second |

  That counts from the newest input in a frame. From every input, scrolling
  through a 220,000-line file (2560x1440 on Linux, 4K on Windows, median ms;
  "late" starts a frame just before the refresh, by the margin given):

  | | Now | Triple buffering, uncapped | Late |
  |---|---|---|---|
  | Linux, 60 Hz | 26 | 13 | 12 (3 ms) |
  | Linux, 144 Hz (1600x1000) | 11 | 8 | 7 (3 ms) |
  | Windows, 60 Hz | 25 | 38 | 14 (5 ms) |
  | Windows, typing | 30 | 30 | 13 to 15 (5 to 6 ms, and drawing on for 0.5 s after each key) |

  A frame takes about 0.5 ms on Linux and 3 ms plus 1 ms of GPU time on that
  PC, so nearly all of "now" is a finished frame waiting for its refresh.
  Too small a margin is worse than none: 3 ms on Windows gave 40 ms at 34
  frames a second. Drawing on after a key gains nothing on Linux.

  **Decided and built (2026-12-22):** frames start late
  (`render::FramePacer`, one for each window). The margin is what recent
  frames cost, CPU and GPU, plus some room: 1.5 ms at first, 1 ms more after
  each missed refresh, and 0.25 ms less after 1,800 frames in time (never
  under 1 ms). There's no delay for the first frame after a pause, or when
  the margin is longer than a refresh. On Windows, drawing goes on for 0.5 s
  after input that changed something; the cost is about 20% of one core
  while typing on that PC, up from 10%. Osmium itself, median ms from every
  input:

  | | Before | Built | Margin it settled on |
  |---|---|---|---|
  | Linux, 60 Hz, scrolling | 26 | 12 to 13 | 2 to 3 ms |
  | Linux, 144 Hz, scrolling | 11 | 7 | 3 ms |
  | Windows, 60 Hz, scrolling | 25 | 13 | 5 to 6 ms |
  | Windows, 60 Hz, typing | 30 | 14 | 6 ms |
- **Several windows: decided and built (2026-12-22).**
  - **Each window on its own clock**, so a 144 Hz and a 60 Hz screen each get
    their own rate. There's still one thread and one loop: it serves whatever
    is due first. A frame that's nearly due goes before a wait for another
    window, and a wait lasts 4 ms at most. Two windows that both draw all the
    time keep the rate that one has (KWin without a screen: about 134 of 144,
    55 of 60), also when one is minimized.
  - **A class for each window**, `AppWindow` in `src/app/`: the system's
    window, the widgets, palette, menu, caret and frame timing. `main.cpp`
    keeps what's shared: files, settings, commands and the loop.
  - **Messages** ("Saving…", errors) show in the focused window's status
    line. The others keep showing their own file's path.
- **Events** have the number of the window they're for. "The user closed this
  window" and "the app is to quit" are two events.
- **Widgets.** One `ui::Tree` per window, as already planned. The toolkit
  gains a divider, a title bar, menus, and drag-and-drop: a drag has a
  payload, and widgets say where it could land.

#### Dragging between windows

Inside one window a drag is ordinary mouse events. Between windows it
depends on the system:

- **Windows and X11:** the app can ask where the pointer is on the desktop
  and move its own windows, so Osmium does all of it with SDL
  (`DesktopDrag`). Windows says which window is on top at a point. On X11
  the one of ours that was used last is taken to be, even if another
  program's window covers it.
- **Wayland:** an app doesn't know where its windows are, can't place them,
  and isn't told what's under the pointer outside them. The way to do it is
  a system drag-and-drop with the `xdg_toplevel_drag_v1` protocol, which
  carries a window along with the pointer. SDL 3.4.18 can't start one, so
  Osmium makes those calls itself (`WaylandDrag`), on SDL's connection but
  with an event queue of its own. **Dependency approved by the owner
  (2026-12-22)**, see §4.

  SDL refuses every drag that isn't files or text, and the compositor goes
  by an app's last answer. So Osmium answers after SDL's turn, twice, as
  its own turn sometimes comes first. SDL needs no patch (tried on KWin
  6.8.4).

**Built (2026-12-22)**, and tried on Wayland (KWin), X11 (XWayland) and
Windows:

- When the pointer leaves the window, the tab gets a window of its own at
  once, which the system carries along (`CarriedTab` in `src/app/`). If a
  document window has only one tab, dragging that moves the window.
- Over another Osmium window that would take the tab, the carried window
  turns invisible, and the other one shows where the tab would go: a gap
  among its tabs, or a shaded area.
- Dropped anywhere else, the window stays where it is. Escape puts the tab
  back in its old place, if that pane is still there.
- A compositor without the protocol: letting go outside makes a new window,
  and `tab.toNextWindow` is the way back.
- A click that brings a window to the front now also does what a click does
  there (SDL used to swallow it). Otherwise a tab in a window behind
  couldn't be dragged at the first try.
- On Wayland the carried window is a child of the one its tab came from, for
  as long as the drag lasts. KWin raises whatever window a drag rests on for
  a second or is dropped on, which would leave another program's window
  covering Osmium's; at the end it raises the carried window, and its parent
  with it.
- Known: until then, resting a tab on another program's window for a second
  does bring that one to the front, as with any drag in KDE.
- Known: under XWayland, after Escape during a drag, the next press of the
  button is lost.

#### Order of work

Each step works on its own and gets its own walkthrough:

1. **`TextState`**: carets move out of `Buffer`. Nothing looks different.
   **Built (2026-12-21).**
2. **Panes**: the workspace model, splitting, tabs for each pane, dividers.
   **Built (2026-12-21):** `PaneLayout` (how the space is divided),
   `Workspace` (panes and tabs) and `PaneArea` (the widgets).
3. **Title bar and menu** in the main window, and the setting. Starts with
   a test of moving, resizing and double clicks. **Built (2026-12-21):**
   `Menu` (what's in it), `MenuPopup`, `TitleBar`, and the title bar part of
   `platform::Window`. On Windows it's drawn, but moving, resizing and
   double clicks aren't tried yet; nor is anything on X11.
4. **Dragging in a window**: reordering, between panes, onto edges.
   **Built (2026-12-22):** `ui::Drag` (the toolkit's part), `TabDrag` (what
   follows the pointer) and `PaneArea` (where a tab may land).
5. **Document windows**: the renderer split, `tab.toNewWindow` and
   `tab.toNextWindow`, tabs in the title bar, drop to tear off. **Built
   (2026-12-22)**, and tried on Wayland, X11 (XWayland) and Windows. A
   dropped tab's window opens under the pointer, except on Wayland. A new
   window is 960x720.
6. **Live tearing** between windows. **Built (2026-12-22).**
7. **The desktop's buttons and colors. Built (2026-12-22).**

Not in this design: restoring windows and panes at the next start, tearing
off panels other than files, and dragging tabs to or from other programs.

### 10.6 Folders and panels

Milestone 4's first slice. **Decided** by the owner (2026-12-22). Its four
steps are built (2026-12-22): panels with the file tree, `.gitignore`, changes
on disk, and creating, renaming and deleting. So is quick open, which came
next.

#### Panels

- **Decided: a panel is a tab**, like a file's. The first is the file tree;
  the terminal, the problem list and the debugger's come later. It can be
  dragged wherever a file's tab can: to any side of a pane, among other
  tabs, to another window, or out to a window of its own. So there's one
  system for both, and document windows may hold panels.
- **Decided:** the file tree starts in a pane of its own at the **left** of
  the main window. Ctrl+B hides it, and brings it back where it was.
- **Decided:** files never open in a pane that has only panels, and such a
  pane keeps its width (or height) when the window is resized.
- There's one of each panel at most. Its × hides it, as Ctrl+B does. If the
  place it had is gone, it comes back at the left of the main window.
- The main window always keeps one pane for files, even an empty one.
- A panel can have the focus, and has its own shortcuts. Commands about a
  file (Save, for example) then go to the file that had the focus last.
  Ctrl+Shift+E goes to the file tree, and Escape back to the text.
- In the model, a `Tab` holds either a file with its `TextState`, or the
  kind of panel it is. The panels' widgets are made once and given to
  whichever `PaneArea` shows them (`PanelWidgets`).

How that's built:

- **Panes with only panels are fixed** in the `PaneLayout`: they have a
  length in logical pixels (240 wide or 200 high at first) instead of a
  share. In a very narrow window they give way, so files keep some room. As
  soon as a file is in such a pane, it takes a share like the others.
- **A panel that had a pane to itself leaves it in the layout, hidden**, so
  it comes back in exactly that place, whatever was split or closed
  meanwhile. One that was among other tabs goes back among them.
- After every move the `Workspace` tidies up: it closes empty panes, and
  adds one for files if the main window has none left.
- When a pane closes, the focus goes to the last one used **with files**,
  so closing the last file with Ctrl+W doesn't go on to close panels.
- Until a folder is opened the file tree is hidden. Opening one shows it
  and gives it the focus.

#### The folder

- **Decided: one folder for each running Osmium.** Opening another replaces
  it, once unsaved changes are dealt with. For two projects, Osmium is
  started twice.
- It's called the **project** in the code (**decided**), as `Workspace` is
  the class with the windows, panes and tabs. `osmium_project` is a new
  library without widgets or GPU, so it can be unit tested.
- `project.open` (Ctrl+K Ctrl+O) shows the system's folder dialog. A folder
  or files can also be given on the command line. Without either, there's the
  start screen (§10.7).
- Replacing a folder closes all its files. The first folder leaves files
  that are open already as they are.
- **Decided: a folder is read when it's first expanded**, on the worker
  pool. Quick open makes its own list of all files.
- Folders come first, then files, both by name without regard to case.
  Files starting with a dot are shown; `.git` isn't.
- **Decided: a double click opens a file**; one click selects it. A folder
  is expanded by one click on its arrow, or a double click. With the
  keyboard: the arrows move, expand and collapse, and Enter opens.
- Only the rows in view are drawn, so a folder with 100,000 files costs no
  more to show than a small one.

#### `.gitignore`

- **Decided:** ignored files are **shown dimmed**. Quick open skips
  them, and search will.
- Our own parser for the pattern syntax. It reads the `.gitignore` of each
  folder from the repository's top down (which may be above the opened
  folder), `.git/info/exclude`, and the user's own file at its usual place
  (`~/.config/git/ignore`). Git's configuration isn't read, so another place
  set there isn't noticed.
- What applies in a folder is worked out on the worker that reads it, from
  what applied in the folder around it. In an ignored folder everything is
  ignored, so nothing more is read there. A repository inside another one
  starts afresh.
- If the opened folder is ignored itself, that doesn't count: it was chosen
  all the same. Outside a repository nothing is ignored.
- **Differs from git:** files that are ignored but tracked anyway are dimmed
  too, as git's index isn't read. Otherwise the answers were compared with
  `git check-ignore` on 16,800 random repositories. Only patterns with `**\/`
  (a needless backslash) came out differently.
- A changed `.gitignore` in an expanded folder counts at once. Lists that are
  elsewhere (above the opened folder, `.git/info/exclude`, the user's own)
  count when the folder they apply to is read the next time.

#### Changes on disk

- Only **expanded folders** are watched, and the folders of open files.
  With inotify on Linux and `ReadDirectoryChangesW` on Windows, on one
  thread that sleeps until something happens. If the system says it lost
  track, the folders are read again.
- **Decided:** an open file that another program changed is **reloaded
  quietly if it has no unsaved changes**. The cursors and the scroll
  position stay, and undo takes it back. With unsaved changes nothing is
  touched: the status line says so, and saving asks before overwriting.
- An open file that's deleted stays open, marked as unsaved.

How that's built:

- The `FolderWatcher` only says in which folders to look again. What comes
  within 100 ms is reported together. Writing to a file doesn't make the tree
  read its folder; creating, deleting and renaming do.
- **On Windows, everything below the opened folder is watched at once**, and
  what isn't in an expanded folder is dropped. A folder that's being watched
  is open, and while it is, Windows doesn't let anyone rename the folders
  around it.
- A folder is watched before it's read, so nothing in between is missed.
  What's collapsed isn't watched, so it's read again when it's expanded; what
  was known of it is shown until then.
- When a folder is read again, what's still there keeps its state: expanded,
  selected, and at the same height on the screen.
- For each open file the `FileSession` keeps the text it had on disk (which
  shares its memory with the buffer's), and its time and size. Only if those
  differ is it read again, on a worker, and only another text counts as a
  change. So a file that's merely touched, or our own save, is none.
- **A save checks that itself, just before writing.** So another program's
  change isn't overwritten unasked, even if the watcher missed it.
- To take over a change, the lines that differ are found (`TextDiff`, Myers'
  algorithm) and only they are replaced. That's what keeps cursors and views
  in place. Beyond 1000 changed lines everything between the first and the
  last is replaced at once; cursors in there keep their line and column.
- With unsaved changes, the file counts as unsaved until it's saved, even if
  the edits are undone, as it isn't what's on disk any more.
- Changes made by other computers on a network drive may go unnoticed until
  the file is saved.

#### Creating, renaming, deleting

- **Decided:** a name is typed **in the row itself**, which becomes a text
  field. Enter uses the name, and so does a click elsewhere; Escape leaves
  it as it was. After Enter, a name that's taken is refused, and the field
  stays. After a click it's gone, and the status line says what was wrong.
- **Decided:** started with keys while the tree has the focus (Ctrl+N new
  file, Ctrl+Shift+N new folder, F2 rename, Delete), from a **right-click
  menu**, or from the command palette. The File menu has the first two.
- **Decided: deleting moves to the system's trash without asking**, and the
  status line says so. Where there's no trash (some network drives), it asks
  before deleting for good.
- **Decided:** on Linux the trash is **our own code**, after the
  freedesktop.org specification. On Windows the system does it
  (`IFileOperation`; that needs ole32 and shell32, which are parts of
  Windows).
- **Decided:** open files follow when they or their folder are renamed. When
  they're deleted, those without edits are closed; the others stay open,
  unsaved.
- A new one goes in the selected folder, or next to the selected file. A new
  file is opened, except after a click elsewhere, as that's where the user
  wants to be. The opened folder itself can't be renamed or deleted here.
- Given while something else has the focus, "Move to Trash" only goes to the
  tree: what's selected there may not have been in sight.

How that's built:

- The `FileTree` knows which row is being named; a new file's is an extra
  one, right below its folder's, until it exists. The `FileTreeView` puts a
  `TextField` in it. If another program deletes what's being named, it ends.
- The `Project` does it on a worker, and then reads the folder again.
- **Renaming and deleting take turns with saves**, in the `FileSession`: they
  wait for running ones, and new ones wait for them. Otherwise a save could
  bring a file back at its old path.
- Nothing is ever overwritten: the system is asked to rename only if the new
  name is free, in one step (`renameat2`, `MoveFileExW`).
- On Linux, files on the home folder's drive go to the trash there, and
  others to the one at the top of their drive. Nothing is copied: if a file
  can't be moved there, that counts as having no trash.
- On Windows, a file that doesn't fit in the Recycle Bin would be deleted for
  good without a word. So Osmium listens in, and stops it to ask first.
- Names Windows can't have, or takes for something else ("NUL", "a:b", a dot
  at the end), are refused there.

#### Quick open

- **Decided:** Ctrl+P (`file.quickOpen`) shows the folder's files in **the
  command palette's box**, which is a general one now: a `Picker` that shows
  any `PickerList`. Each row has the file's name, and its folder dimmed.
- **Decided: the files are listed each time it opens**, on a worker. Until
  that's done, the list from the time before is used. Nothing is watched.
- **Decided: before anything is typed, recent files come first**, the latest
  at the top, and then the others. The file the user is looking at isn't one
  of them, so Ctrl+P Enter goes back to the one before. Closed files count
  too, until Osmium closes, and so do files outside the folder.
- **Decided: matching always runs on a worker.** Only one search runs at a
  time; what's typed meanwhile is looked for next, and results that come too
  late are dropped. Enter waits for the rows that belong to what was typed.
- A match in the file's name alone comes before one that takes its folders.
  Then the score decides, then which file is more recent.
- What git ignores is left out, unless it was open recently. Links to
  folders aren't followed. The list stops at a million files, and the box
  shows the best 1000.
- Measured (2026-12-22): listing takes 0.7 ms for Osmium's 196 files, 44 ms
  for 35,000, and 0.3 to 1 s for 208,000. Matching those takes 20 to 40 ms.

#### Find and replace in a file

- **Decided: a box between a pane's tabs and its text**, with a second row
  for replacing. Ctrl+F opens it and Ctrl+H opens both rows; F3 and Shift+F3
  go on and back, also without the box. In the box: Enter, Shift+Enter, Tab
  to the other field, Alt+C matches case, Alt+W finds whole words, Alt+S only
  looks in the selection, Alt+R shows or hides the second row. In the second
  field Enter replaces, and Ctrl+Enter replaces all.
- **Decided: it jumps while the user types**, to the first match after where
  the cursor was. All matches are marked, and the box shows "3 of 12".
  Escape closes it, with the current match selected.
- **Decided: what's searched for is shared** by all panes and windows, with
  the options and the replacement. Each pane has a box of its own, which
  stays open when another tab is shown.
- **Decided: replacing all** goes through the whole file, or the selection.
  That's switched on by itself if several lines are selected when the box
  opens. It's one step for undo.
- One selected line, or part of it, becomes what's searched for.
- **Searching is always done on a worker**, on a snapshot. One search runs at
  a time; Enter and the others wait for it. The text is read in blocks of
  256 KB. Without matching case, both sides are made small letters first,
  which never changes how many bytes they take (Latin, Greek, Cyrillic).
- An edit moves the matches along at once, and then they're searched for
  again. So the marks don't flicker, however large the file is.
- At most a million matches are found, to look through or to replace at
  once; the box shows a "+" then, and the status line says so.
- With more than 1000 to replace, those close to each other are replaced
  together with what's between them, as each replacement takes some time.
- `Finder` finds and replaces, `FindBox` is the box, and `buffer/TextSearch`
  searches, for find in files too.
- Patterns: see "Regular expressions" below.

#### Find and replace in files

- **Decided: a Search panel**, which docks like the file tree and starts as a
  tab beside it. Ctrl+Shift+F opens it, and Ctrl+Shift+H with the field for
  replacing. What's found is grouped by file, one row for each line. A click
  or Enter opens it there; F4 and Shift+F4 go to the next and previous one
  from anywhere.
- **Decided: it searches while the user types**, 120 ms after the last
  letter. A new search stops the one before, whose results stay until there
  are others. Enter searches again, with the files listed anew.
- **Decided: the panel's text is its own.** Opening a result hands it to the
  find box, so F3 goes on in that file. The find box doesn't change the panel.
- **Decided: replacing changes closed files on disk**, and open ones in their
  tab, where they're unsaved and undo works as usual. It **asks first**, with
  the number of matches and files. **One command takes it all back**
  ("Undo Replace in Files", also a button in the panel), except in files that
  were changed since. That's for the latest replacement, until Osmium closes.
- Delete leaves a line or a file out of the results, and so out of the
  replacement.
- What git ignores isn't searched, nor are links to folders, files that
  aren't text (a zero byte in the first 8000), or files over 100 MB. The
  panel says how many couldn't be read.
- It stops at about 100,000 matches, and shows a "+" then.

How that's built:

- `project/FileSearch` and `FileReplace` do it for one file. `FolderSearch`
  is what the panel shows, `FolderReplace` replaces and takes back, and
  `SearchView` is the panel. `osmium_project` uses `osmium_buffer` for it.
- **Several workers search at once.** Each takes one file after another for
  30 ms and then lets other jobs go first, and one worker stays free. Results
  come in the file tree's order.
- **Open files are searched as they are in the editor**, and again after each
  edit, only that one. Other changes on disk show up with the next search.
- Each match keeps where it begins and ends, nothing more. Before replacing,
  the file is read again: if any of its matches isn't there any more, it's
  left alone. To take it back there's a hash of the new text, the places, and
  what was there.
- Replacing takes turns with saves, 32 files at a time. While it's running
  Osmium doesn't quit.
- Measured (2026-12-22, on 24 threads): Osmium's 228 files take 2 ms, 35,000
  files 43 ms once the system has them in memory (500 ms before), and 208,000
  files 0.4 to 2 s. The main thread was never busy for more than 3 ms.

#### Regular expressions

**Decided and built (2026-12-23).** Alt+X or the `.*` button switches them on,
in the find box and in the Search panel.

- **Decided: a table of states, made as it goes** (a lazy DFA, as in RE2). The
  pattern becomes a program that matches the text's UTF-8 bytes. All places
  in it that could be reached by now are one state, and which state follows
  for which byte is worked out once, when the text first needs it. A second
  table, for the program backwards, finds where a match begins.
- Each table takes up to about 2 MB, then it starts over. A pattern can
  become at most 50,000 instructions.
- **Decided: no lookaround**, and no back references: both have a message.
  The syntax is Perl's otherwise, as far as `core/Regex.h` lists it.
- **Decided: a match only spans lines if the pattern says so**, with `\n` (or
  `\r`, or `(?s)`). `\n` also matches "\r\n", and `$` is before that.
- **Decided: `$1` in the replacement**, also `${1}`, `${name}`, `$0` and `$$`,
  with `\n`, `\t` and `\\`. A group the pattern doesn't have stays as it's
  written. Groups are only looked for when replacing, by a slower matcher
  that goes through the match once more.
- `\w` and `\b` go by the same rule as whole words: nearly everything beyond
  ASCII is a letter. `\b` even takes the no-break space for one.
- A match may be empty, such as `^`. It's marked by a thin line.
- An invalid pattern finds nothing: the box says "Not valid" and the status
  line why; the panel says it above its results.
- `core/Regex` is the engine, `RegexProgram` reads the pattern and
  `RegexTable` has the tables. `buffer::Searcher` uses it for both searches,
  and `buffer::Replacer` makes the replacements.
- **Finding one match takes time in step with the text.** Finding all of them
  can take longer in one case: if after each match the pattern has to look
  far ahead whether there's a longer one (`a(.*b)?`). Without `\n` that's no
  further than the line's end.
- Measured (2026-12-23): about 850 MB/s in memory, whatever the pattern.
  34,600 files take 0.7 s on one thread, and 0.5 s for plain text. Replacing
  10,000 matches with their groups takes 18 ms on the main thread, and a
  million 1.8 s.
- Checked against Python's `re` with 100,000 random patterns. Only 4 found
  something else: those that repeat a group that can be empty.

#### Order of work

**Decided:** in steps, each with its own walkthrough. The first of the
three agreed on is split here, as docking makes it larger.

1. **Panels as tabs, and the file tree**: opening a folder, expanding,
   opening files, docking. *(Built 2026-12-22.)*
2. **`.gitignore`**, with the dimming. *(Built 2026-12-22.)*
3. **Changes on disk**, in the tree and in open files. *(Built 2026-12-22.)*
4. **Creating, renaming, and deleting** to the system's trash. *(Built
   2026-12-22.)*

The rest of milestone 4 follows in this order (**decided**): quick open
*(built 2026-12-22)*, find in a file *(built 2026-12-22)*, find in files *(built 2026-12-22)*, session restore *(built 2026-12-22, §10.7)* with recent folders and
the project's own settings, then UTF-16 *(built 2026-12-23, §7.1)* and zoom *(built 2026-12-23, §10.2)*.

**Decided** for searching: first plain text, with whole words and matching
case, then **our own regex engine**, whose time grows in step with the text
(so no backreferences) *(built 2026-12-23)*.

### 10.7 What's remembered

**Decided** by the owner and **built (2026-12-22)**; tried on Wayland (KWin)
and Windows.

It's all in the **system's state folder**, nothing in the project's:
`$XDG_STATE_HOME/osmium`, usually `~/.local/state/osmium`;
`%LOCALAPPDATA%\osmium` on Windows.

#### Sessions

- **Each folder has its own session**: its windows and their sizes, panes,
  tabs, which are in front, the primary caret and its selection, the scroll
  position, where hidden panels were, and the expanded folders. Opening the
  folder brings it back. Undo history isn't kept, nor where windows were on
  the screen.
- Carets are saved as line and column, and files that are gone are left out.
  Files opened before the session is there stay, and in front.
- The main window takes its saved size when Osmium starts with the folder,
  or it's opened from the start screen. Replacing another folder leaves the
  window as it is.
- Without a folder, no tabs or layout are remembered.
- Written when Osmium quits or the folder is replaced, and in the background
  5 seconds after a change (placeholder), in case Osmium ends otherwise.
- `SavedSession` is the data and its JSON; `Workspace` makes one and
  arranges everything by one; `SessionStore` has the files.
- **One Osmium has a folder's session at a time.** It holds a lock on a file
  (`FileLock`), which the system lets go of however the program ends. If the
  folder is open in another, a message box asks: **Open Anyway** or Cancel.
  Opened anyway, there's no session, and none is saved.

#### Unsaved changes

- **Quitting still asks** about each changed file.
- **Unsaved text is backed up while typing**, for a crash or a power cut: a
  worker writes a copy one second after the last change, or after ten
  seconds of typing without a pause. Large files wait longer, a second for
  each 20 MB. (All placeholders.) Saving or closing the file removes its
  copy, and quitting removes them all.
- Each running Osmium has its own folder of copies with a lock beside it. A
  folder whose lock is free was left by one that ended.
- **After a crash, a message box asks** whether to restore the changes or
  discard them, when the folder they belong to is opened; for files without
  a folder, at the next start. Closing the box restores them, as that loses
  nothing. The start says if there are unsaved changes in a folder that
  isn't being opened.
- Restored text is an edit that can be undone. If the file on disk isn't
  what the text was based on, it's treated like any file changed on disk:
  saving asks first.
- The old copies are removed only once there are new ones. If two crashed
  with the same file, the later one is asked about first, and the other the
  next time.
- Being ended by a signal counts as a crash.

#### Recent folders

- **Osmium without arguments shows a start screen**: up to 8 recent folders,
  Open Folder, New Project and Open File. It's there whenever nothing is
  open. The setting `window.reopenLast` (off by default) opens the last
  folder instead, unless another Osmium has it open.
- `project.openRecent` (Ctrl+K Ctrl+R, and in the File menu) lists them in
  quick open's box. The latest 30 are kept (placeholder); one that's
  gone is dropped when it's chosen.
- `project.new` (Ctrl+K Ctrl+N) makes an empty folder, at the place and with
  the name given in the system's dialog, and opens it. Templates come when
  building is supported.

## 11. Code style and conventions

The owner reads and debugs all of the code, so code is written to be read.

- **C++23. Decided (2026-12-19).** Slag stays on C++20; Osmium uses
  C++23 for `std::expected` (below), and may use other C++23 features
  that GCC, Clang and MSVC all support. Namespace `osmium`.
- **Readable over clever.** No template metaprogramming beyond the
  basics, no macro-generated code where a plain function will do, no
  hidden control flow. Prefer straightforward structs and functions.
- **Debuggable.** Debug builds that are fast to build and fast enough to
  use. Data structures that a debugger can show (std types, or our own
  with GDB pretty-printers / a `.natvis` file).
- **Standard library allowed** (it isn't a dependency). Our own containers
  only where measured need justifies them (the text buffer, arenas).
- **Errors. Decided (2026-12-19):** like Slag, no exceptions and no RTTI
  (`-fno-exceptions -fno-rtti`, `/EHs-c- /GR-`); fallible functions
  return **`std::expected<T, Error>`** (**Decided 2026-12-19**), where
  `Error` (placeholder) holds an error code and a message (e.g. which
  file, and the OS error text). Results are `[[nodiscard]]`. (Applies to the C++ code; the C# plugin host uses .NET's
  normal exceptions.)
- **Memory accounting.** Large allocations are tagged by subsystem
  (buffers, glyph atlas, LSP, ...) so a debug overlay can show where the
  memory went. That's what makes the low-memory goal checkable.
- **Naming. Decided (2026-12-19):** as in Slag and Crucible: namespace
  `osmium`, PascalCase types, camelCase functions and variables, no `m_`,
  `PascalCase.h/.cpp` files, lowercase folders.
- **Formatting:** `.clang-format` in the repo root (start from Slag's).
- **C#. Decided (2026-12-19):** as in Crucible: standard .NET
  conventions, root namespace `Osmium`, PascalCase types, members and
  files, `_camelCase` private fields, file-scoped namespaces, nullable
  reference types on; `.editorconfig` is authoritative and checked by
  `dotnet format`.
- Comments explain *why*, not *what*.
- Design decisions are recorded as short notes in `docs/decisions/`, as
  in Slag and Crucible.

## 12. Build, Slag tracking, and testing

### 12.1 Build

- Osmium is a two-language repository: C++ for the editor, C# for the
  plugin host and the plugin API assembly. CMake drives both (the C#
  projects are built with `dotnet build` from CMake). A build without the
  .NET SDK still produces a working editor, just without plugin support.
- CMake with presets (`debug`, `release`) and Ninja, output in
  `build/<preset>/`.
- Dependencies are fetched at configure time with `FetchContent`, pinned
  by tag or commit and SHA-256.
- Windows uses the D3D12 Agility SDK through Slag's export macro, which
  ships `D3D12Core.dll` next to the executable.

### 12.2 Tracking Slag's `metal` branch

- Osmium pins Slag to a **specific commit on `metal`**, never the moving
  branch head. Updating Slag is a deliberate commit in Osmium.
- The pin lives in `cmake/OsmiumDependencies.cmake`: currently
  `bd29bf9` ("Time render graph passes on the GPU (ADR 0075)"), fetched
  with git, so the commit hash itself verifies the content.
- During development, `FETCHCONTENT_SOURCE_DIR_SLAG` points at the local
  checkout (`~/Claude/Slag`), so Slag changes can be tried in Osmium
  before they are pushed. The `local-debug` and `local-release` presets
  in `CMakeUserPresets.json` (machine-local, not committed) set it.
- When `metal` is merged into `master` (Slag 2.0), Osmium switches its
  pin to the corresponding `master` commit or release tag. This is
  tracked as open item 16 in §15.2 and checked at each milestone.

### 12.3 Testing

- doctest unit tests for everything that doesn't need a window: buffer
  (including randomized edit sequences checked against a naive string
  model), JSON, LSP/DAP message parsing, VT parser, lexers, `.gitignore`
  matching, settings layering.
- Protocol tests against scripted fake servers (an LSP "server" that
  replays recorded conversations).
- Performance benchmarks for the budgets in §1, run by hand before each
  milestone closes.
- Visual tests (screenshot comparison) later.

## 13. Milestones

Each milestone is small enough to walk through in full. The order puts a
usable editor as early as possible.

**Gaps filled (2026-12-22):** some of §5.1's features had no milestone. They
are now in M4 (session restore, UTF-16, zoom, recent files and
workspaces), M5 (the editing helpers, column selection) and M6
(notifications). The minimap moved from M3 to M5, and M4 comes first.

| # | Milestone | Done when |
|---|---|---|
| M0 | Skeleton | CMake project, Slag + SDL3 fetched; a window that clears to a color through Slag on Linux; redraws only on events. **Done 2026-12-19** (see below) |
| M1 | Text on screen **(done 2026-12-21)** | Own font reader; text-rendering evaluation (§10.4) decided; glyph atlas; a read-only view of a file with scrolling. **File view decided (2026-12-19):** the text is held in the rope (§7, built now); files are opened from the **system's open dialog**; loading runs on the worker pool (§6.2); **smooth pixel scrolling** (wheel and touchpad; keys by lines and pages); the view lives in a new **`editor` module** with the atlas-to-texture glue that textlab shares |
| M2 | Editing | Text buffer (§7), cursor, selection, typing, undo/redo, save; unit and randomized tests. **Decided (2026-12-21):** built **all at once**; an **`editor::Buffer`** in the GPU-free `osmium_document` library holds the text, cursors, undo log and saved state, and saves (the view draws it); the model holds **multiple cursors and selections from the start**; undo as in §7; **saving** writes a temporary file beside the original and renames it over, falling back to writing in place where a rename would break something (hard links, an owner or permissions that can't be kept, a folder that can't be written), a symlink's target is what's written (Vim's `backupcopy=auto` approach), and a **read-only file is refused** with an error (Save As still works); the **caret blinks** whenever the window has focus (a small, deliberate exception to idle CPU, §1); with **unsaved changes**, closing the file or quitting asks: save, discard or cancel (a system message box) (opening asked too, until tabs arrived in M3; saves write the text as it was when asked for, in order); a **kill signal** (SIGTERM, or Ctrl+C in the terminal) quits at once, without asking |
| M3 | Editor shell | UI toolkit; tabs, splits, command palette, keybindings, settings, themes, status bar. **Decided (2026-12-21):** built in slices; before the first, opening and saving move out of `main.cpp` into a GPU-free class with its own tests; the first slice is the **UI toolkit (§10.1) and tabs** (built 2026-12-21). **Tabs, decided (2026-12-21):** Ctrl+Tab goes through files by how recently they were active; opening an open file switches to its tab; Ctrl+W, a middle click or the × closes a tab, asking about unsaved changes; closing the last leaves the start screen; quitting asks about each changed file in turn, and cancelling keeps everything open. The second slice is **commands, shortcuts and the user's key file** (§10.2, built 2026-12-21), the third the **command palette** (§10.2, built 2026-12-21), and the fourth **settings and themes** (§10.2, built 2026-12-21). The fifth was **panes, tearable tabs and windows** (§10.5, built 2026-12-22). The **minimap** moved to M5 (2026-12-22) |
| M4 | Workspace | File tree, file watcher, quick open, find and replace in file, find in files, `.gitignore`; recent files and workspaces; **session restore**, with unsaved changes; opening UTF-16 files; font and UI zoom |
| M5 | Highlighting | **First step built 2026-12-23: lexers and colors (§8.4).** **The editing helpers and column selection, too (§8.5), and the minimap with a scrollbar (§8.6): all built.** Lexer format, C++ and C# lexers, incremental re-lexing; the editing helpers that need to know strings and comments: **auto-indent, bracket matching, auto-closing pairs, comment toggle**; column selection; the **minimap** (from M3), which can then show the colors |
| M6 | LSP | JSON-RPC, clangd: diagnostics, completion, hover, go to definition, then the rest of §5.1; then C#; **notifications** for problems (§5.1), as servers are the first to need them |
| M7 | Terminal | PTY, VT parser, terminal panel |
| M8 | Tasks | Task definitions, CMake and dotnet presets, problem matchers |
| M9 | Debugger | DAP client, breakpoints, stepping, variables, debug console |
| M10 | Plugins | C# plugin host and API assembly (§9.3), IPC, crash recovery, hot reload, an example plugin; language support moves there. **Comes before the rest of M6** (Decided 2026-12-25) |
| M11 | Windows | Feature parity on Windows (D3D12), installer **[Open]** |
| 1.0 | Release | Budgets met, docs written, licenses collected |

**M0 results (2026-12-19, release build, RX 7900 XT, Mesa 26.3, Wayland):**
idle CPU 0 (no ticks over 4 s); resident memory 49 MB, of which 5 MB is
Osmium's own heap and 44 MB is mapped shared libraries, mostly the GPU
driver; executable 3.5 MB. Startup time is not measured yet.

Windows builds are kept compiling from M0 on, even though parity comes
at M11, so platform assumptions don't creep in unnoticed. That's checked
on the owner's Windows PC over SSH; there's no hosted CI. First done on
2026-12-22 (MSVC 14.44, RTX 2070 SUPER, D3D12): debug and release build,
the unit tests pass, and the window opens, draws and closes.

**Known cost:** Slag's allocator reserves 256 MB the first time each kind of
memory is needed (its ADR 0061), and Osmium needs three kinds for a few MB
of data. On Windows two of them count as the process's memory: 617 MB. On
Linux the process shows only 51 MB, but holds another 514 MB of system
memory and 293 MB of the graphics card's through the driver. Blocks that start at
4 MB and double, tried in a copy of Slag, give 115 MB on Windows, and
51 + 10 + 41 MB on Linux. **Decided (2026-12-22):** Slag stays as it is;
it's mainly for games, which the large blocks suit.
**To come back to:** Osmium can avoid the large blocks by itself, by
reserving a few small memory blocks and placing its buffers and textures in
them (`slag::Placement::placed`); all of them are made in `src/render`.
Not tried yet. Also there: Slag's extra compute and copy queues, which
Osmium doesn't use, cost about 20 MB on Windows.

## 14. Risks

- **R1 — GPU baseline.** *Closed (2026-12-19):* accepted as-is, no
  fallback renderer (§3).
- **R2 — Slag is changing.** The `metal` branch is in active development
  and pre-1.0 releases may break the API. Pinning (§12.2) contains this.
- **R3 — Scope.** v1 includes an editor, LSP, a terminal, tasks, a
  debugger and plugins. Each is a project on its own. Milestones keep the
  editor usable early; any milestone can move after 1.0 if needed.
- **R4 — Accessibility.** A custom GPU-rendered UI is invisible to screen
  readers unless we implement the platform accessibility APIs (AT-SPI on
  Linux, UI Automation on Windows) ourselves. Not planned for v1;
  user-friendly includes this eventually. The retained widget tree
  (§10.1) maps onto these APIs naturally.
- **R5 — IME and text input.** Complex input (CJK IME, dead keys) depends
  on SDL3's support on each platform, Wayland especially. Tested early
  (M2).

## 15. Decisions

### 15.1 Decided

| Decision | Section | Date |
|---|---|---|
| Goals: fast, low memory, user friendly | §1 | 2026-12-19 |
| Built on Slag, tracking the `metal` branch; C++ | §12.2 | 2026-12-19 |
| Linux primary, Windows secondary, macOS later | §3 | 2026-12-19 |
| GPU baseline accepted, no fallback renderer | §3 | 2026-12-19 |
| Osmium is zlib-licensed; permissive dependencies only, each cleared with the owner first | §4 | 2026-12-19 |
| SDL3 for the platform layer | §4.1 | 2026-12-19 |
| Approved dependencies: SDL3, .NET runtime/SDK, doctest, Slang, JetBrains Mono (OFL) | §4.1 | 2026-12-19 |
| M1: own font reader (read whole file, lazy outlines), own MSDF generator, no FreeType/msdfgen even for the evaluation; font reader built first | §10.4 | 2026-12-19 |
| Fonts: one bundled OFL font + system fonts via our own scan | §4.1 | 2026-12-19 |
| v1 scope: LSP editing, file tree/projects, terminal, tasks, DAP debugger, plugins, minimap | §5.1 | 2026-12-19 |
| C# default language server: Roslyn LanguageServer | §8.2 | 2026-12-19 |
| Text buffer: persistent B-tree rope | §7 | 2026-12-19 |
| Plugins: C# on .NET in an out-of-process host; shared host + `isolated` flag; native tier later | §9 | 2026-12-19 |
| UI toolkit: our own, retained mode | §10.1 | 2026-12-19 |
| Settings, keybindings, themes: JSON with comments | §10.2 | 2026-12-19 |
| C++: no exceptions, no RTTI | §11 | 2026-12-19 |
| Naming: as in Slag and Crucible (C++ and C#) | §11 | 2026-12-19 |
| Threads: main thread owns state; one I/O thread per child; worker pool; only snapshots and messages shared | §6.2 | 2026-12-19 |
| Modules: one static library per module, created as needed; headers next to sources | §6.3 | 2026-12-19 |
| Rendering: on demand; full redraw with UI-cached geometry; one instanced-quad pipeline, bindless textures | §10.3 | 2026-12-19 |
| Text comparison: `tools/textlab` exe; subpixel positions (4 steps); MTSDF; side-by-side plus flip view | §10.4 | 2026-12-19 |
| MSDF overlaps: removed before generating (subdivision to find crossings) | §10.4 | 2026-12-19 |
| Keyboard input: our own `platform::Key` enum, mapped through the keyboard layout, plus modifier flags; typed text comes later as separate text events | §6.3 | 2026-12-19 |
| textlab: magnifier follows the mouse; measurements to the console | §10.4 | 2026-12-19 |
| Rope (first version): built in M1 with edits; own intrusive atomic ref count; 512–1024-byte leaves, 8–16 children, to be measured | §7 | 2026-12-19 |
| M1 file view: rope-backed; open dialog; loaded on the worker pool; smooth pixel scrolling; `editor` module | §13 | 2026-12-19 |
| Text rasterizing: our own coverage rasterizer (MSDF code kept, unused) | §10.4 | 2026-12-19 |
| Color space: sRGB blending by default; linear stays switchable | §10.3 | 2026-12-19 |
| Glyph atlas: skyline packer; new page when full; ASCII preloaded, rest on first use; MSDF scale from derivatives | §10.4 | 2026-12-19 |
| Quads: bindless structured buffer; 32-byte packed layout with a clip-rect table; shaders embedded in the executable | §10.3 | 2026-12-19 |
| C++23; errors as `std::expected<T, Error>` | §11 | 2026-12-19 |
| Undo: a log of edits (with their reverses) on the persistent rope; grouped by runs of typing | §7 | 2026-12-21 |
| M2: all at once; `editor::Buffer` in `osmium_document`; multiple cursors in the model; Vim-style safe save; caret always blinks while focused; save/discard/cancel prompt, but kill signals quit without asking | §13 | 2026-12-21 |
| UI layout: rows and columns (fixed, natural or shared sizes); events go to the target, then up | §10.1 | 2026-12-21 |
| M3: in slices; opening and saving move into a tested class first; then UI toolkit and tabs | §13 | 2026-12-21 |
| Tabs: recent order for Ctrl+Tab; one tab per file; quitting asks about each changed file | §13 | 2026-12-21 |
| Commands: by name, routed like events; bindings with named contexts and key sequences; the user's key file in the same slice | §10.2 | 2026-12-21 |
| Command palette: Ctrl+Shift+P, recent first; an overlay layer in the widget tree; fuzzy matching; text fields built on `Buffer` | §10.2 | 2026-12-21 |
| Themes: colors by role, on a built-in base; follow the system's light or dark by default; user settings now, the workspace layer in M4 | §10.2 | 2026-12-21 |
| Tabs can be torn off into windows of their own and dropped back; a file can be open in several tabs, each with its own carets | §10.5 | 2026-12-21 |
| One main window (menu, project browser, panels) and document windows (tabs and panes); closing the main one quits | §10.5 | 2026-12-21 |
| Tabs drag between windows live; libwayland-client and `xdg-toplevel-drag` for that on Wayland | §4, §10.5 | 2026-12-22 |
| Our own title bar, holding the menu or a document window's tabs; a setting for the system's | §10.5 | 2026-12-21 |
| Panes, windows and title bars: the design in §10.5, in M3; undo is per file; opening an open file shows its tab | §10.5 | 2026-12-21 |
| Panels are tabs, dockable anywhere; the file tree starts at the left | §10.6 | 2026-12-22 |
| One folder per Osmium, read as it's expanded; ignored files dimmed; a double click opens; changed files reload if unedited; the code calls it the project | §10.6 | 2026-12-22 |
| M4 starts with the folder, then quick open, find in a file, find in files; own regex engine after plain search; searching on workers | §10.6 | 2026-12-22 |
| Quick open: the palette's box; listed each time it opens; recent files first; matching on a worker | §10.6 | 2026-12-22 |
| Find in a file: jumps while typing; text and options shared, a box per pane; replacing in the file or the selection | §10.6 | 2026-12-22 |
| Find in files: a Search panel, searching while typing; replaces on disk after asking, with an undo | §10.6 | 2026-12-22 |
| On KDE, the desktop's own colors for the whole window and its title bar buttons, by default; our own small SVG reader | §10.5 | 2026-12-22 |
| Round window corners with our own title bar, 6 px by default; a change to Slag for transparent windows | §10.5 | 2026-12-22 |
| Sessions: one for each folder, in the system's state folder; unsaved text backed up while typing, asked about after a crash; one Osmium per session | §10.7 | 2026-12-22 |
| A start screen with recent folders and New Project; reopening the last folder is a setting, off by default | §10.7 | 2026-12-22 |
| Project settings: `.osmium/settings.json`, only about editing | §10.2 | 2026-12-22 |
| Fonts: the interface in the desktop's own, files' text in JetBrains Mono; both are settings | §4.1 | 2026-12-23 |
| Regex: lazy DFA, no lookaround, across lines only with `\n`, `$1` in replacements | §10.6 | 2026-12-23 |
| Zoom: of everything, or only the files' text (also Ctrl+wheel); the same in all windows; remembered, but not in the settings | §10.2 | 2026-12-23 |
| Encodings: files keep theirs, told only by the byte order mark; it can be changed; damaged UTF-16 is kept as it was | §7.1 | 2026-12-23 |
| Features without a milestone placed in M4, M5 and M6; minimap moved to M5, after M4 | §13 | 2026-12-22 |
| Lexers: regex rules in states; the state of each line kept, lines colored as they're shown; one file per language; few guesses | §8.4 | 2026-12-23 |
| Editing helpers: indented as the file is; pairs closed only where nothing follows; levels by brackets; pasted lines moved as an undo step of their own; the pair at the cursor marked | §8.5 | 2026-12-23 |
| Column selection: a cursor for each line that reaches the block; Alt+drag, middle drag, Alt+Shift+arrows; pasted as a block | §8.5 | 2026-12-23 |
| Minimap: words as colored bars, moves along with long files, on by default but not in narrow panes; a thin scrollbar with marks for the whole file | §8.6 | 2026-12-23 |
| Positions: byte offsets; UTF-8 to language servers, UTF-16 to those that can't | §7.3 | 2026-12-24 |
| Language servers: first step (clangd, problems, notifications), with its details | §8.1 | 2026-12-24 |
| Language support goes entirely into plugins, which look like language servers to the editor; the host keeps no copy of a text unless a plugin subscribes; M10 before the rest of M6; C++ moves once its plugin is equal | §9.2, §9.5, §13 | 2026-12-25 |
| Plugin host for .NET 10 or newer; JSON-RPC for all messages; where plugins are, permission, crashes, the panel, hot reload, settings, icons, the TODO plugin; xUnit for C# tests | §4, §9 | 2026-12-26 |

### 15.2 Open

| # | Question | Section | Status / proposal |
|---|---|---|---|
| 1 | Rope details: leaf size, branching, summaries | §7 | Proposals in §7; measure in M2 (undo grouping decided 2026-12-21) |
| 2 | Large files: relax the 1 GB budget or hybrid memory-mapped leaves | §7.2 | Load fully for now; decide before 1.0 |
| 3 | Text shaping: own shaper vs HarfBuzz (rasterizing is decided: coverage, §10.4) | §10.4 | Own simple shaper first; revisit for ligatures or complex scripts |
| 4 | Syntax highlighting: whether tree-sitter is wanted beside the lexers | §8.4 | Lexers built 2026-12-23; tree-sitter deferred |
| 5 | Process model: DAP, plugins, shells as child processes (decided for LSP) | §6.1 | Proposal, not yet reviewed |
| 11 | Retained UI design: further widgets (basics, layout and event routing decided 2026-12-21) | §10.1 | Added as needed |
| 13 | In-house components: VT parser, file watching, PTYs (JSON and regex are built) | §4.2 | Proposal, not yet reviewed |
| 14 | Windows installer format | §13 | Decide at M11 |
| 16 | Switch the Slag pin from `metal` to `master` once merged | §12.2 | Check at each milestone |
| 17 | Which GPU on multi-GPU machines: Slag's default `HighPerformance` (used in M0) or `LowPower` (integrated GPU, less power; but the monitor may hang off the discrete GPU) | §10.3 | Keep default; revisit if power matters |
| 19 | D3D12 Agility SDK (Microsoft license, pulled in by Slag on Windows): accept for Osmium's Windows builds | §4 | Decide before M11 |
