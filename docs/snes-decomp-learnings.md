# SNES decompilation playbook

This is a complete method for decompiling a SNES game that was written in
hand assembly. I wrote it for whoever starts a new SNES decomp, so you can
get to work right away without relearning any of this.

You end up with two things. **The decompilation is the assembly:** symbolic,
commented source that rebuilds the ROM **bit exact**. **The C goes alongside
it:** readable C for every routine, **proven behavior exact** against the
running original. The C is also what runs natively on nativeshvc.

| | What it is | Exact to |
|---|---|---|
| Assembly | the decompilation; the record of the game | the original, bit for bit (the whole ROM rebuilt with 0 differing bytes) |
| C | the companion effort; what runs natively | the original's behavior (each routine's inputs to outputs, every access in order) |

The C never replaces the assembly as the record. Where they disagree, the
assembly and the original ROM are right.

All of this was learned on a whole-game decomp of a cartridge with three
processors: the 65816 S-CPU, a Super FX coprocessor and the SPC700 sound CPU.
In about eight days, every routine on all three was symbolic, commented
assembly with the whole ROM rebuilt byte for byte, and every routine's C was
proven against the running original. The lessons apply to any SNES game.
Where one is about a particular chip (the Super FX or the SPC700), its
section says so, and you can skip it if your game doesn't have that chip.

**How to read this.** Section 0 is the rules to work by. Sections 1-4 cover
the standard and what to build. Section 5 is the order of work. Sections 6-12
are the rules and traps, and each one cost real time to learn. Sections 15-20
cover what comes after the decomp: the standard for timing, running the C
natively on nativeshvc, plain C, and an Enhanced mode. Read section 15 before
you write a line of timing code.

Treat every rule here as settled. Each was tried the other way and failed.
Only reopen one if you have new evidence.

---

## 0. Rules of engagement

These are the rules that cost the most time and money when they were broken.
They apply to any working session.

1. **Get evidence before you edit.** When something fails, get the real
   artifact: the divergent call, the first differing access, the trace diff,
   or the stall report from *both* sides. Find the exact instruction, address
   or value that's wrong, then make one fix. Never edit on a hunch and rerun
   to see what happens.
2. **Prove every gate can fail before you trust it.** Plant a bug (add 2 to a
   result, drop a store, read the wrong byte) and watch the gate go red. If a
   gate has never failed, it hasn't proven anything. A coverage gate that
   checked nothing shipped once, and fixing it made the numbers drop, so the
   day looked like it had gone backwards.
3. **Read over your inputs before any long run.** Is the runner binary newer
   than its sources? Does every script have a trace? Does every tool that
   writes records handle the new kind of work? Have other sessions' pending
   changes landed? If the answer to any of those is no, a 12-minute gate is
   12 minutes thrown away.
4. **Say how long every run will take,** watch it, and kill it if it goes
   over by ~50%. Don't leave orphaned emulator processes behind. Put a
   timeout on anything that can block. macOS has no `timeout`, so use an
   alarm wrapper, and kill the children too.
5. **Default to one working session.** Fleets of parallel sessions burned a
   large budget for very little output. Parallel lanes are only worth it when
   the work splits cleanly, by bank or by CPU, and each lane commits every
   verified result immediately. Say what a multi-session plan will cost
   before you start it.
6. **Commit as you go.** Commit each verified routine or batch right away,
   with explicit pathspecs. Uncommitted lane work has been lost.
7. **Report outcomes in bytes and tiers.** Leave out the process and the
   tooling details.
8. **Decide process yourself,** such as when to gate and in which order. Only
   ask about what's really the maintainer's call: pushing, deploying,
   touching other folders, and harness changes that invalidate every trace.
9. **If the project requires it, keep tool attribution and provenance out**
   of the repo, the commits and the generated files. A pre-commit hook can
   enforce it, and can reject typographic dashes too.
10. **When you're told to stop, stop.** Don't run any more batches after
    that.
11. **State the limits before you build.** Before building anything against a
    standard, write down what the method can't reach: cases it doesn't cover,
    outside dependencies, scale it hasn't been tested at. Put that to the
    maintainer first. A timing pipeline was once built for hours before
    anyone admitted its limits. It only handled straight-line code, with
    ~13,000 places left, and console divergences capped how much could be
    paired. All of that could have been known from the first reads. When a
    run shows a new limit, report it right then.
12. **Integrate in the first hour.** The real bugs in a generator or
    converter only show up when its whole output runs in the game. One spent
    ~7 hours polishing names and gotos before its first end-to-end run, then
    found its bugs one rebuild at a time. Run the whole thing end to end
    first, and get it correct before you make it pretty.
13. **Diff first, and take the biggest cause first.** Compare the original
    with the C directly, per interval and per access. Rank the causes by
    bytes or clocks and fix the largest. A whole day went into fixing one
    tool failure at a time and rerunning on coprocessor timing. Once the
    original's fetches were set beside the C's, the three real causes took
    minutes each.
14. **Use the cheapest proof that works, and only do a full run when the
    whole game has to run.** For pure renames, compare object files.
    Identical objects prove it, with no run at all. For behavior changes, run
    the scripts that reach the changed code. Do one full gate when a step is
    done. Seven 12-20 minute gates in one session for small changes wasted
    hours, and so did re-sweeping every script to reconfirm known facts.
    Before any run, name the new fact it will give you and the smallest set
    of runs that will give it.
15. **"Done" means it meets the full standard.** A step was once reported
    done at "meter 0" while thousands of functions were still on a register
    copy. That read as misleading, and rightly so. If something is a stepping
    stone, say so in the same sentence, with its count, every time. Never
    define a metric that the compromise can satisfy.
16. **Be exact about what matched.** "IDENTICAL" means 0 difference in
    everything compared, timing included. If the state matches and the time
    is off, say "state matches; timing off by N clocks (X%)".
17. **Report status at least every 5 minutes** of work, in one line with a
    count or percentage. Going hours without a report isn't acceptable.

---

## 1. The standard

There are two standards, one for each thing you deliver. The assembly is bit
exact, and the C is behavior exact. The tiers below are the order work gets
certified in. They don't rank one above the other. The C is certified first
because that's how you prove what a routine means, and the assembly is
finished as symbolic source at T4.

### Tiers (per routine)

| Tier | Meaning |
|---|---|
| T1 | traced; in the raw intake with address labels; reassembles exact |
| T2 | C written and filed, assembly named and filed; not yet certified |
| T3 | C certified behavior exact: all T3 gates pass |
| T4 | T3, and its assembly is symbolic and byte identical in place in the whole image |

**M1** is every routine at T3. **M2** is every routine at T4 and the whole
ROM rebuilt byte exact.

### T3 gates

- **Gate 0, complete.** The C has `WHAT IT DOES:` and `HOW:` above it, and
  states its entry contract (M, X, DB, D, inputs, outputs, clobbers). There's
  no TODO, FIXME or guess left in it.
- **Gate C, covered.** The script suite executes every byte of the routine.
  If there's a table inside it, the suite reads it.
- **Gate A5, per call.** Every call of the routine in every script matches
  its C. Only IDENTICAL passes. The verdicts are IDENTICAL, DIVERGENT,
  UNVERIFIED (every differing call was overlapped by an interrupt or DMA) and
  UNCOVERED.
- **Gate A7, whole image lockstep.** Every routine's C is swapped in at once
  and run in lockstep with the original, and every script is identical on
  every frame.
- Verdicts are measured on **committed source** that includes the C's last
  change, and they're recorded with the revision.

### T4 gates

- The assembly is filed with the same header as the C.
- **It's symbolic.** There's no hexadecimal literal outside an immediate. An
  address is a name, and a place inside a table or record is a name plus a
  decimal index (`!oam_tile+4*5`, `!bank0_base+N,x`, bank operands
  `!name>>16`).
- The whole ROM rebuilds with 0 differing bytes.

### Measuring progress

- **Count bytes, never routines.** Every entry point you file or trace splits
  the code into more routines, but the bytes stay put. The headline number is
  the code bytes inside certified routines over every code byte of the game.
- **The denominator includes code no script runs,** which the static census
  finds (section 9). Without it you can show 100% while dead routines are
  still unfiled.
- **Credit bytes by filed span,** which can differ from what the catalog
  says. Each byte takes the tier of the tagged routine whose filed span (tag
  to next tag) holds it. Crediting by "start to last traced byte" counts
  unfiled code next to a filed routine as certified. That silently overcounted
  by ~1.2 KB once.
- One classification feeds every bar and map, so they can't disagree. Always
  query counts from the tree, and never quote them from prose.

### Every routine's header (C and asm alike)

```
@routine BB:AAAA Name
WHAT IT DOES: purpose in game terms
HOW: how it does it
Entry: widths, DB, D, inputs. Exit: outputs, flags, what it clobbers.
```

A pre-commit hook rejects a new tag without WHAT/HOW, and rejects files named
after addresses. File routines by what they're responsible for, never by
address range. That means area folders such as system, video, menu, game
modes, hud, object, render, coprocessor, math, save and audio, with the same
areas in C and asm.

---

## 2. First checks on a new game

1. Is it hand assembly or compiled? Search the ROM for C-compiler frames
   (`TSC; SEC; SBC #n; TCS`). If you don't find any, it's hand-written
   assembly and there's no compiler to match. The decompilation is then
   symbolic assembly that reassembles to the same bits (the assembly lane),
   and the C beside it carries the proven meaning (the C lane). This playbook
   assumes that case.
2. Read the header. You want the mapping (LoROM/HiROM), the coprocessor
   (cart type), the ROM and RAM sizes, and the vectors. Native NMI/IRQ vectors
   may point into WRAM, at stubs written at boot, so a static walk from the
   vectors can miss whole trees.
3. Identify the coprocessors and the sound driver. The coprocessor could
   be a Super FX, SA-1, DSP-n and so on. The S-CPU uploads the SPC700's
   program, so work out which driver it is. It's often Nintendo's N-SPC or a
   variant, and a game may upload a second driver that replaces most of the
   first.
4. Look for witnesses. These are other regions, other revisions, games on
   the same engine, and public disassemblies of any of them. A disassembly
   without human names is only useful for ISA semantics. Measure how much a
   witness gives you before you build on it.
5. Treat public RAM maps and notes as hints, never as the truth.

---

## 3. Toolchain and repo

- Pin everything inside the repo, staged by a setup script. Never rely on
  what's installed on the host. Only accept a toolchain after a control set
  passes.
- The assembler is asar 1.91. It handles 65816, Super FX and SPC700. For
  the control, take an image holding all 256 65816 opcodes (12 width-dependent
  immediates in both widths, 268 forms) and all 256 Super FX opcode bytes,
  written in the same text forms the intake uses. It has to reassemble with 0
  differing bytes. Do the same for the SPC700, with a decoder that round-trips
  all 256 opcodes in asar syntax.
- The emulator core is bsnes (libretro), patched, with every speed
  shortcut off: `bsnes_ppu_fast`, `bsnes_dsp_fast` and
  `bsnes_coprocessor_delayed_sync` OFF, and overclocks at 100. A frontend that
  answers no option queries silently gets the fast defaults, so confirm the
  setting applies. The run gets roughly twice as slow when it does. Code marks
  from fast traces are fine, but anything that compares state frame by frame
  isn't.
- The layout is per game, so several decomps can share one repo:

```
src/<game>/<area>/            the behavior-exact C companion
src/<game>/include/           machine model, CPU op helpers, RAM maps
asm/<game>/<area>/            the decompilation: bit-exact assembly, same areas
asm/<game>/include/           hw.inc, wram.inc, rom.inc, macros.inc, spc.inc
config/<game>/                ramcode.csv, verdict ledgers (A5, A7)
tools/<game>/                 runner, build, gates, census, drafters
tools/<game>/scripts/         gate scripts; plays/ and states/ for chunking
tools/common/                 hooks, provenance check
tools/toolchains/             pinned asar + core, local core patches
docs/<game>/                  PLAN, HANDBOOK (one rule per finding), dated notes
reference/<game>/             ROMs (untracked)
build/<game>/                 everything generated
```

- Keep ROM bytes out of the repo. Data in the intake is an `incbin` of a
  baserom extracted from the user's own ROM.
- Put what you learn in the repo when you find it, instead of leaving it
  only in session notes. Use a handbook of one-line rules, each linked to a
  dated note.

---

## 4. The architecture to build

### 4.1 Core patches (bsnes)

For a game with a Super FX and the SPC700, seven patches were needed, in this
order. Drop the coprocessor's if your game doesn't have one, and write the
equivalent if it has a different chip.

1. Trace and dispatch hooks for the S-CPU. This patch needs:
   - a per-instruction event with PC, M, X, E, DB and D
   - who touched each ROM byte (opcode, operand, data, DMA)
   - per-access read and write events
   - interrupt events
   - bus-cycle events (read, write, idle, interrupt poll) with clocks
   - an exec hook called at every instruction that can run C in place
     (`int (*exec)(pc)`)
   - calls to get and set registers, make one real bus access with the CPU's
     own timing, replay a recorded cycle sequence, take a pending interrupt
     from a given state and run its handler, run original code from a state
     until PC and S reach given values, read the clock, and charge clocks
   - a snapshot of WRAM 128K + coprocessor RAM + VRAM 64K + OAM 544 + CGRAM
     512 + APU RAM 64K, for comparing frames
2. Coprocessor hooks, here for the Super FX. You need an event per
   instruction (address, end of the previous instruction's fetch, opcode), per
   clock step, per game pak RAM access, and per cache line fill and flush. You
   also need a run-in-place hook in the chip's main loop, and calls to get and
   put its whole state, spend its clocks, make one bus access, fill a cache
   line, flush, and fetch a code byte without spending time.
3. A trace break at state loads. Without it, edges across a load make fake
   routines.
4. Run out. This runs original code until a return takes S above a value.
5. SPC700 trace. For each APU address, record flags (opcode, operand,
   data, more than two different bytes fetched) and the bytes fetched, plus
   edges.
6. SPC700 checker hooks for run-in-place and accesses. Mark the dummy read
   of the byte after an instruction as not being a data access.
7. SPC700 store reads. When a store reads its target, that's an access but
   it isn't a data read.

Rebuild the core into a new file and `mv` it in. Never overwrite it while a
gate runs. Rebuilding the core or the runner invalidates every trace and
result.

### 4.2 The headless runner

`runner --rom ROM --script FILE --out DIR [--trace] [--check LIB | --lockstep LIB] [--only ADDR,...]`

The script language has one command per line:

```
wait N | hold B+B N | press B+B [N] | repeat N ... end
shot NAME | dump NAME (WRAM + coprocessor RAM) | save NAME | load PATH
poke ADDR BYTES        between frames (save data the game could hold)
set ADDR BYTES         applied when the next call starts
call ADDR [long] [keep] [noreturn] [a= x= y= p= db= d=] [frames=N]
     [press=B@F ...] [frame=PPDD] [php] [phb] [rti=PP] [vblank]
fx BANK:ADDR stop=ADDR [rN=..] [keep]        coprocessor (Super FX) unit start
spccall APU [a= x= y= psw= at=] [noreturn] | spcset APU BYTES
```

The buttons are B Y SELECT START UP DOWN LEFT RIGHT A X L R, with a `2.`
prefix for player 2.

`call` is the unit test. A stub in work RAM does a JSR (or a JSL with `long`)
to ADDR with those registers, on the game's current state. Then the machine
is put back, or kept if you pass `keep`. For inner entries, these options set
up the trampoline:

| Option | Entry | For code that ends |
|---|---|---|
| `long` | JSL | RTL |
| (none) | JSR | RTS |
| `php` | JSR to PHP; JMP | PLP; RTS |
| `phb` (with long) | JSL to PHB; JML | PLB; RTL |
| `frame=PPDD` (long) | JSL to PEA PP DD; JML | PLB; PLP; RTL |
| `frame=PPDD` | JSR to PEA; JMP | PLB; PLP; RTS |
| `rti=PP` | interrupt frame from a bank 00 stub | RTI |
| `vblank` | may start in vblank | screens with NMI off |
| `noreturn` | runs frames, machine left as it ends | resets, halts, demo loops |

Stubs have to sit outside every WRAM copy of code. Find a range the game
never uses, which is often near the top of bank $7F. The SPC stub sits at an
APU address no trace ever touches.

`--trace` writes rommap.bin (who touched each ROM byte and how, with widths),
wram_exec.bin, a coprocessor-RAM exec map, spc_exec.bin and edges.csv.

### 4.3 The C machine model

```c
uint8_t rd8(uint32_t addr);            /* 24-bit S-CPU address space */
void    wr8(uint32_t addr, uint8_t v);
rd16/wr16/rd24                          /* low byte first, as the CPU does */
Regs65816 cpu;                          /* a, x, y, s, d, db, p, e, pc, unwound */
nz8/nz16, P_C..P_N                      /* flag helpers */
void call_routine(uint32_t addr, int long_call);   /* computed calls, handler tables */
void jump_routine(uint32_t addr);                  /* tail JMP into a handler */
void jump_routine_pushed(uint32_t addr, const uint8_t *pushed, int n);
void jump_original_code(uint32_t addr);            /* idle loops, stack resets */
```

`cpu_ops.h` holds single instructions on the register file (op_adc16 with
decimal mode, op_sbc8, op_lda16, op_cmp16, op_rep/op_sep, op_plp and so on),
for routines whose exit flags follow every instruction. A coprocessor gets its
own pair. For the Super FX that's `gsu.h` and `gsu_ops.h`, with the register
file and ops, gsu_rd8/wr8, gsu_r14, gsu_getb, gsu_plot/rpix, mult/umult/fmult,
push/pull, and the pending prefix fields. `spc.h` holds spc_rd/spc_wr, spc_dp,
spc_push/pull, spc_call(abi, ret), spc_ret and spc_jump_original.

Each routine is a readable C function with arguments and return values, plus
an `abi_Name` wrapper that maps registers to and from it. The wrapper is the
entry contract in code. A later conversion replaces the wrappers with plain C
that calls the engine (section 17).

Here's the house style, with an example routine:

```c
/*
 * @routine BB:AAAA RandomStep
 * WHAT IT DOES: Steps the generator: each of its three state bytes becomes
 * the previous result minus it, with the borrow carried along ...
 * HOW: A chain of 8-bit SBCs from carry clear.
 * Entry: any widths, D = $0000. Exit: A low byte = the new seed; P unchanged.
 */
uint8_t RandomStep(void)
{
    int c = 0;
    uint8_t a = rd8(RANDOM_SEED);

    a = sbc8(a, rd8(RANDOM_S1), &c);
    wr8(RANDOM_S1, a);
    ...
}

void abi_RandomStep(void)
{
    cpu.a = (uint16_t)((cpu.a & 0xFF00) | RandomStep());
}
```

And here's the same routine in the decompilation's assembly, placed in the
image with `%at`:

```
; @routine BB:AAAA RandomStep   (same header)
%at($BBAAAA)
RandomStep:
    php
    sep.b #$20
    lda.b !random_seed
    clc
    sbc.b !random_s1
    sta.b !random_s1
    ...
    plp
    rts
```

### 4.4 The hybrid library

`hybrid.py` compiles all the C into one shared library. Every `@routine` tag
has to have an `abi_` wrapper. The build generates the table that maps
addresses to wrappers, with separate tables for the S-CPU, the coprocessor and
the SPC. The coprocessor and SPC entry tables are read from the catalog at
build time, so rebuild after you re-catalog.

`@alias BB:AAAA` registers the same C at a ROM copy's address.

Jump entries are found by regex, so `call_routine(0xXXXXXX` needs a literal
address right after the parenthesis. A ternary there broke A7 everywhere.

### 4.5 A5, the per-call oracle (no timing)

The original runs untouched. On entry to a routine that has C, record its
writes, with the values they replaced, and its hardware reads in order. At the
return, rebuild the entry memory by undoing the writes, then run the C on the
entry registers with the hardware reads replayed. Registers, flags, memory and
hardware writes all have to be identical.

Writes from interrupt handlers are undone but not compared. Calls that an
interrupt or DMA overlapped are reported and never judged. Nesting works too:
if a checked routine calls another, both are checked. The logs have to be able
to grow, because an upload polls thousands of times per call. If the C reads
past the end of the replay, stop it.

### 4.6 A7, the lockstep oracle (timing)

After the load, fork. The parent is the original and the child is the hybrid,
with the C swapped in. The parent records every call's bus cycles. The child
runs the C on the live machine, returns the way the routine would, and replays
the original's exact cycle sequence. Compare the snapshot after every frame,
plus the number of coprocessor calls per frame. This is what it needed before
it matched:

1. Replay the exact cycle sequence instead of one lump of clocks. A
   refresh pause in the last idle cycle made calls 40 clocks late, and the SPC
   handshake lost a byte per frame.
2. A frame can end inside a call, so judge the stack at the caller's
   level. Judge the frame-end stack from S at the start of the instruction,
   because a frame can end mid-push.
3. A replay can outlive its frame, so copy a call's cycles before
   replaying them.
4. Hardware and coprocessor RAM accesses interleave. Replay the original's
   cycles up to the matching access, then make that access for real with the
   CPU's own timing. Work RAM is accessed at once.
5. Calls can span many frames. Use a ring of ~128 frame snapshots and a
   ring of cycle records. Each side waits only for what it needs, and a wait
   that never ends stops both sides with a report from each.
6. Record the return frame for computed entries too, such as RTL/RTS
   dispatch (push return, push handler-1, RTL), as well as JSR and JSL.
7. Give the core the C's P before each replay. It was polling interrupts
   with a stale I flag.
8. Don't serialize under lockstep in unit calls. bsnes runs the CPU to a
   save point first, so the hybrid ran off the record. Install the call exec
   hook once and reinstall it after loads, because the core saves and restores
   hooks around interrupt handlers.
9. There were two deadlocks under load, and they looked like random "stuck
   waiting" stalls. One was a coprocessor wait that never drained the S-CPU
   ring. The other was coprocessor ring backlog from the run-ahead. You can
   reproduce this kind of thing with 6-8 parallel copies.
10. States can load during an open call. The original cuts the record. The
    hybrid replays it out and restores its hook.
11. Each unit call is its own lockstep piece, with one extra frame after
    it, and it fails if it compared 0 frames. A noreturn piece ends at an
    RTS/RTL back at the exit S, wherever it lands, so its WRAM gets compared.

Run negative controls on day one. Dropping a bank step from one C routine
should fail A5 on every call that crosses the bank, and A7 on every script.
Reading the wrong byte failed nearly every call (over 97%).

### 4.7 The gate

It's one command, `gate.py --full`. It builds the hybrid from **HEAD**, not
from the working tree. It runs A5 and A7 at the same time, sharing the cores,
then the image gate, the census and progress. Expect a few minutes early on,
and over ten at the end with a few hundred scripts.

To make it fast:

- Cut plays into chunks. Long play scripts from power-on are cut every
  ~500 frames into chunks that `load` a state saved at the cut. The state is
  the whole machine, so a chunk runs exactly as that stretch did. Then
  **prune**. Keep chunks greedily by how many new ROM bytes they execute,
  until none adds any. The total coverage doesn't change.
- Use seeded random-play scripts. Random taps through menus, and random
  play from a level's start, reach options and events that hand-written
  scripts never do, and they're repeatable.
- Run incrementally. Only rerun scripts that reach changed C. Staleness is
  per C file, so changing a widely included file reruns nearly everything.
  Rebuilding the runner or core makes every carried result stale.
- Give each script a STUCK timeout of a few minutes, so a hung lockstep
  fails instead of hanging the gate.

---

## 5. Order of work

**Phase 0, bootstrap (day 1).** Set up the layout, hooks and provenance check
before the first commit. Confirm it's hand assembly. Stage the assembler and
run its control. Build the core headless with trace hooks and the speed
shortcuts off.

**Phase 1, a raw byte-exact skeleton (day 1).** Write a dozen or so scripts
that drive every mode from power-on, and trace them. Build the code map, which
says for each byte whether it's code, operand or data on each CPU, and which
widths were seen. Code that runs from WRAM is folded back onto ROM using a
ramcode table of copies. Then emit the whole ROM as T1 assembly, with traced
bytes as instructions with explicit operand sizes and everything else as
`incbin`. The image gate should show 0 differing bytes. From here on, every
asm edit is checked against the whole ROM. Filed asm placed with `%at(addr)`
is assembled in place, and the raw generator skips its bytes.

**Phase 2, the oracles (day 1-2).** Build A5, then A7. Prove them on one tiny
routine with negative controls. The APU upload's byte send is a good first
one. Get the coprocessor into the oracles on day 2, and build the catalog from
traces.

**Phase 3, the routines, bottom up.** A worklist gives you the routines whose
every byte is traced and whose callees already have C, smallest first. For
each batch:

1. Draft it, then write the C and the asm.
2. Build, and check it's byte identical.
3. Re-catalog and rebuild the hybrid.
4. Run A5 on the scripts that reach the routines.
5. Write unit scripts for the paths nothing reaches.
6. Lockstep every new piece, with frames compared > 0.
7. Commit, run one gate for the batch, and commit the records.

**Phase 4, closing coverage and the census.** Write unit scripts for every
uncovered path, file dead arms as inner entries, and run the static census for
code nothing names (section 9).

**Phase 5, the SPC700.** Trace, fold, catalog, translate, and file the asm.
Start this lane early rather than last, because it needs its own core patches
and gate bits.

For a sense of pace, here's how one game went. By the end of day 2, about half
the routines traced so far had C, most of them at T3. Code bytes at T3 were
~68% on day 6, ~91% on day 7, and 100% (all three CPUs) on day 8.

---

## 6. Writing C that passes the oracles

### 6.1 Access order is behavior

Lockstep places each RAM access the C makes on the original's next access of
the same kind to the same byte. So the C has to touch each byte **exactly as
often and in exactly the order** the asm does. Almost every lockstep failure
was one of these:

- Two RAM reads in one expression, or in one call's arguments. C leaves
  the order unspecified. Always write `a = rd8(x); b = rd8(y);` in asm order.
- Reading something again. This could be an abi wrapper re-reading RAM to
  compute an exit register or flag, a pointer re-read per character, or a
  table position re-read.
- Using a local where the asm uses RAM. If the asm does an INC, DEC or ADC
  on a RAM byte in a loop, a C local stored at the end is wrong. A sum kept in
  a RAM byte on every iteration has to stay that way.
- Storing before reading. If you read a value after a store that the asm
  makes later, or the other way around, it lands a frame off inside long
  calls.
- Writing an M16 word load as two rd8s. Also, a 16-bit read-modify-write
  writes the high byte first.
- P or DB written to the stack by C called from C. They land on other
  addresses, so keep them in locals.

These bugs hide. A routine can pass for weeks while it's swapped in as its own
call, then fail once another routine's C calls it directly, because inside one
long call the misplaced read lands a frame ahead. What you'll see is "call to X
not in the original's record", with the hybrid a frame ahead. To find it, log
where each access was placed. The one placed hundreds of entries ahead is the
bug.

An **access-order checker in A5 mode**, which compares the C's access sequence
with the original's, finds most of these without lockstep. Run it over every
script with every routine watched, and group the flags by address. Take the
smallest call for each address and dump both sequences. Filter the original
down to addresses the C touches, treat `w(a+1) w(a)` as a 16-bit store, and
read the first divergence. One sweep like that took the flags from 6,204 to
551 in one pass. It has a blind spot: reading *less* often passes, so check
the outermost caller too.

### 6.2 Exit registers and flags

These were behind most of the A5 exit bugs:

- ASL's carry, ADC clearing V, and CMP's carry.
- A final PLP that restores 8-bit index, which clears the X and Y high bytes.
  Use `op_plp`.
- A callee that returns with M 16-bit, so the caller's next LDA is a word.
- Long wrappers that PHA with M 8-bit, which leave B as the callee left it.
- An 8-bit compare where the routine before it left M8.

When the exit flags follow every instruction, model the routine with the
cpu_ops instruction helpers instead of by hand.

### 6.3 Control flow the C can't model directly

- Computed calls and handler tables: use `call_routine(0xADDR, long)`. If
  the target already has C, call its `abi_` directly. call_routine to C still
  counts as "calls original code" and makes A5 inconclusive.
- Tail jumps into handlers: use `jump_routine`. If the jump target is just
  `JSL X; RTL`, call X's abi. A JMP to a bare RTL is a plain return.
- Code reached with pushed values still on the stack: use
  `jump_routine_pushed`.
- Idle loops (a branch to itself): use `jump_original_code`. A C loop
  makes no access, so lockstep can't time it.
- Stack resets (warm boot): use `jump_original_code`. It ends the
  enclosing call, and the hybrid follows the original from there.
- Width hazards: this is a path that reaches an instruction at a different
  M/X width than the C models, and it's usually a dead or crash path. Hand it
  to the original.
- Routines that leave through the caller's frame: set `cpu.unwound`, with
  S and PC where it lands.
- Inlined helpers may be missing the subroutine's tail, because the tail
  lived in the caller. A5 on the new tag finds it.

### 6.4 SNES specifics that bite

- M, X, DB and D at entry decide how every byte after that decodes and what
  the C receives, so do entry contracts first. A `widths` tool reports the
  widths each routine's first instruction ran with.
- `p=` in a unit call sets widths. `p=30` and `p=10` make X 8-bit, so
  `x=1E8E` becomes `$008E`. Use `p=00` for a 16-bit index.
- Write direct-page addresses in C as `0x0000xx` with D = 0, and object fields
  as base + index + offset (`$7E:204C` = `$2000` + 1 + `$4B`).
- `long,X` reads can cross $7F:FFFF into bank $80, the low WRAM mirror, and
  clobber the stack and RAM interrupt vectors. Other banks' mirrors reach low
  WRAM too.
- Code copied to WRAM (a block of ROM run from a work RAM address) is named by
  its run address and counted at its ROM bytes. Check the byte before a split,
  because one "routine start" was really the previous routine's RTL. A routine
  that straddles the end of a copy needs an alias.
- RTL used as a jump (push address-1, RTL) defeats static walks and A5.
- Inline arguments after a JSR, RTS dispatch and jump tables all make static
  disassembly ambiguous. Trust the traces, and only decode statically from
  entry states you've traced.
- Some paths depend on the scanline. A unit call starts at the first eligible
  instruction after the script line, so its scanline depends on the state.
  Probe every state in parallel and pick one that lands where you need it.
- HDMA can read through RAM the game is writing (bucket heads), so the timing
  of plain RAM writes can show up in CGRAM.

---

## 7. Super FX (GSU) specifics

This is for a Super FX cartridge. Other coprocessors have their own traps, but
the method (the entry rule, buffers as state, unit starts) carries over.

- Calls and returns. There's no stack and no call instruction. A call is
  `LINK #n` (R11 = return) plus a jump (`IWT R15` or `JMP Rn`), and the jump's
  delay slot runs before the callee. A return is a jump to R11 with its own
  delay slot. That can be `JMP R11`, `MOVE R15,R11`, or a saved R11 pulled
  into R15.
- The entry rule for C. You're at an entry when the GSU is about to run the
  routine's first instruction, it got there by a jump and not by falling
  through, and R11 = just past the instruction that ran last. The call ends
  when the GSU is about to run the instruction at that R11 in the same bank. A
  program the S-CPU starts is entered at the instruction after the NOP the
  last STOP left in the pipeline, and it ends at its STOP. The core runs the
  STOP (IRQ and halt). A tail branch isn't an entry, so the C calls the C it
  branches into.
- The caller's delay-slot prefix (WITH, TO, FROM, ALT1-3) applies to the
  callee's first instruction. The C receives it in `gsu.pre_*`, and the hybrid
  restores the prefix state at the return.
- There's a decode trap after `WITH Rn`. `TO Rm` becomes `MOVE Rm,Rn` and
  `FROM Rm` becomes `MOVES Rn,Rm`.
- The ROM buffer is state. Every R14 write starts a fill that takes 5-6
  clocks. GETB waits for it, and ROMB completes a pending fill before it
  switches bank. Keep the buffer's value: take it at entry, refill it in
  `gsu_r14`, and read it in `gsu_getb`. Two shortcuts failed on real calls.
  One computed it from the final ROMBR:R14, and the other kept the entry value
  when R14 ended where it started.
- The RAM buffer. A store that's pending at entry counts as done at entry.
  One that's pending at the return counts as done at the return.
- Stack pushes and LINK return values are visible in RAM, so they go in
  the C.
- GSU RAM reads are timed in lockstep. Read each byte exactly as often as
  the asm does. The S-CPU only polls the status register while the GSU runs.
- Routines that return two levels up pull a saved R11 into R15 from below
  their frame. End the call where it lands. Detect this by the pull
  (`TO R15; LDW (R10); NOP` with R10 >= 4 below entry). R10 dropping isn't
  enough on its own, because a rasterizer may use R10 as data.
- Unit starts are `fx BANK:ADDR stop=`, where stop is a `STOP; NOP` in
  that bank. The NOP after a STOP only runs at the next program start (`keep`
  plus another fx). The fx stub forces R11 = stop, so if a mid-entry needs R11
  as data, pass that value as stop. The fx stub can't set ROMBR, so choose a
  state whose ROMBR at fx start is the bank you need.
- A program that draws ~30 frames in one GSU call overflows the op ring.
  Don't grow the buffers. Stage a minimal input, such as an empty draw list or
  a tiny command list found among the ROM bytes.
- Interpreters and jump webs. One translator emitted a single
  `run(at, ret)` with a dispatch switch on every label, captured computed jump
  values before their delay slot, and re-emitted delay slots that are also
  targets. It gave A5-identical C on the first run for a 30-command
  interpreter. Check LOOP counts against the R13 that's actually live on each
  path.
- Bank copies. Some routines exist identically in two banks. Name them
  with a bank suffix.
- The C runs on the coprocessor's thread, which has a 32 KiB stack, so
  don't use large locals.

---

## 8. SPC700 specifics

- Fold traces onto ROM. The S-CPU uploads block lists (count, APU address,
  bytes). A traced APU address belongs to the ROM byte that put it there.
  Blocks overlap, so a block only counts in a trace when every byte fetched in
  its range equals the block's ROM byte.
- Tag with ROM addresses. The tag is the address of the routine's first
  ROM byte, plus `@spc APU` for where it runs. The asm goes in with
  `%spc(apu, addr)` and `%spc_end()`.
- asar's `includeonce` keys on the path string, so keep SPC asm files at
  the same folder depth as the includes they share.
- Translating the asm to C worked well. Put the entry instruction first,
  use braces on conditional tail calls, only use a tail call when nothing is
  pushed, and do far jumps with `spc_jump_original`. An inner-entry generator
  that exactly reproduced 165 of 166 hand-written functions closed the dead
  arms.
- Declare the bytes an SPC entry uses with `@spcuses`. The hybrid's own
  walk can include bytes the driver rewrites, and then the call is never
  judged.
- Keep crafted state inside what the game would do. An echo delay that was
  too large put the echo buffer over the driver. The DSP zeroed it, the SPC
  ran zeros, the fold rejected the whole trace, and no coverage was credited,
  all without an error. Run a per-block fold check on every new SPC unit
  script.
- The first frames after a load may not be compared, so start SPC pieces
  with a `wait`.
- Three harness traps turned up. A PC-dummy-read filter dropped a real
  read: with X = 0, an indexed indirect `JMP (table+X)` whose table follows
  the instruction reads the table's first byte. Echo-buffer bytes differed at
  frames that ended mid-call. And there was a record-fetch race.
- The SPC's coverage gate must not count the S-CPU's upload reads or store
  dummy reads. When it did, everything passed.

---

## 9. Coverage, dead code and the census

### 9.1 Unit scripts close coverage

Gameplay scripts never reach everything. Unit scripts reach the rest, using
`call`, `fx` and `spccall` with `set` to stage the state. Each call is its own
lockstep piece. Never lockstep a unit script whole.

- Stage RAM instead of playing to the state you need. Dump a good state
  and find the object fields, free lists, random seeds (a zeroed seed gives a
  known value) and contact lists. Leave the state valid after the call. A
  stage variable left on a value that crashes breaks every later frame of the
  piece.
- Dead loops can hang on the game's own data, so stage minimal valid
  inputs.
- A unit call outside the contract hangs the trace. An 8-bit index on a
  list walk will do it.
- A5 skips handlers the game dispatches by RTL. Give each one a direct unit
  call so A5 judges it.
- To probe coverage, trace a grid of scratch scripts in parallel (~3 s for
  140) and greedily pick the calls that add bytes.

### 9.2 File dead code too

- Dead arms become inner entries. Tag the arm's first byte as its own
  routine, with the rest of the routine from there as its C, and call it
  directly. The tag splits the parent's span, so the parent is fully covered.
  Do the same for hardware-only paths (multitap, the PAL region check) and
  paths that crash the game.
- A tag owns every byte up to the next tag. Add a tag at the next jump
  target if you'd otherwise mislabel code.
- Data words inside routines that nothing reads go back to the raw intake.
  Code after them in the same block needs its own `%at` and tag.
- Write the unit calls first and trace them, then draft the asm. Drafters
  that work from traces silently leave out untraced bytes.

### 9.3 The census finds code nothing names

This is a static pass, seeded from every known routine. The vectors alone may
only find about half of the S-CPU's routines, because the NMI/IRQ trees can
start at RAM jumps. It follows calls, jumps, jump tables, and handler pointers
stored in data (immediates stored into a field that another instruction fills
with a known handler). It also follows coprocessor starts and calls (LINK on
the Super FX). Then it looks for two things:

- **Orphans** are untouched gaps after the end of code that decode cleanly and
  call known code.
- Dead code is untouched gaps that decode from first byte to last as
  blocks ending in RTS, RTL or a known jump, using only opcodes the traced code
  uses. On the GSU, every STOP is followed by a NOP, and blocks end in a STOP,
  a jump, or a return plus delay slot.

**Throw out bad decodes** block by block. A decode is bad if it runs into
traced data, BRK, COP, WDM, STP or the middle of a traced instruction, or if
it calls nowhere.

The first orphan rule missed whole dead routines, so verify the census on a
dead routine you already know about. You're finished when it reports 0 unnamed
and 0 orphans.

---

## 10. Gate discipline

- Gate from a commit. Commit the C before you gate. Never edit sources
  between a gate's start and writing its records, because dirty files drop
  routines to T2.
- Rebase on your peers before gating. A gate measured before a peer's
  landing certifies neither side.
- A new script without a trace fails lockstep with "call not in the
  original's record", because its call targets are missing from the catalog.
  Build (which traces it), re-catalog, rebuild the hybrid, then gate.
- A lockstep pass before the routine is cataloged proves nothing, because
  the hybrid ran the original code.
- Check "frames X compared Y" with Y > 0 on every new piece.
- Plant a bug in every new kind of piece. Noreturn calls once passed with
  their WRAM never compared.
- Never `git checkout` the ledgers after a failed gate. It throws away the
  passing results.
- Never run the build while a gate runs. It rebuilds the ROM being graded.
- Wait on a background gate by PID. `pgrep -f` matches the waiter itself.
- Kill by PID or by cwd ownership, never by pattern on a shared machine.
- "A5 1" in a summary can be normal (UNCOVERED rows). A pass is no
  DIVERGENT, A7 0 and image 0.

---

## 11. Debugging recipes

- Name the first wrong access. Use placement logs (where each C access
  landed in the original's record), skip logs, call open/close logs for each
  side, and instruction traces of both sides from a given frame. Then diff
  them.
- Use a private probe runner. Copy the runner sources to a scratch dir,
  add one print, and build there. That answers most questions without touching
  the repo or invalidating traces.
- Bisect by untagging. Export HEAD's source to a scratch dir, rename some
  `@routine` tags so their C drops out, build a library from it, and lockstep
  the one failing script. It takes ~1 minute.
- Compare with the previous commit's library, built in a separate
  worktree.
- If turning tracing on changes a lockstep result, suspect a race on the
  record buffers before you suspect the C.
- For stalls, make both sides print their state (call counts, ring
  counters, current frame), and attach a debugger to the hung child to read
  its frame.
- If something diverges after a peer landed, rebase first. It's often
  already fixed.

---

## 12. asar and asm-filing gotchas

- Put an explicit operand size on every 65816 instruction (`lda.w`, `sep.b`).
- A bare number as a branch operand is a raw displacement and not a target.
  Branch to labels. For unfiled targets, define a label in rom.inc.
- `mvn dst,src` assembles as `54 dst src`, destination first, unlike WDC.
- There's no operator precedence, so parenthesize: `(4*n)+1`.
- A later `!name =` silently overrides the first. Grep before you add a
  define.
- `.local` labels scope to the last global label. A mid-block `%at` with no
  label keeps the parent's scope, and tails shared across headers need
  globals. From outside, a sublabel is `Parent_sub`.
- Drafters that name operands as nearest name plus offset need a rename pass.
  A range that starts in M8 code needs the width given, or it decodes into
  garbage that is still byte exact.
- The image gate doesn't notice asm that stops a few instructions short,
  because the raw intake assembles the rest. The span audit does.
- In the intake, GSU prefix bytes are emitted as separate instructions. Filed
  source uses asar's combined forms for the same bytes.

---

## 13. Parallel lanes (when used)

- Split by bank or CPU, with each lane in its own worktree with its own build
  dir. Land ff-only on main after messaging the peer. Never stash or overwrite
  someone else's uncommitted edits in the main checkout.
- Prefix every shell command with `cd <worktree> &&`. The working
  directory didn't persist, and edits once landed in the main checkout.
- A fresh worktree's build dir looks stale because of its new mtimes, and
  it retraces everything (7-10 minutes, all cores). Touch the cloned traces
  after the checkout and after the states, and keep the cloned runner binary.
- Only one session runs gates and owns the ledgers, and the others hold off on
  emulator runs during a gate. Cap how many emulators run at once on a shared
  machine.
- Make include files append-only. On merge conflicts, keep both sides and
  check that the C still compiles.
- Check every new routine name against all the tags. Names have clashed.

---

## 14. Tools to have on day one

| Tool | Job |
|---|---|
| setup | stage pinned asar + patched core, build the runner |
| runner | headless scripts, trace, check (A5), lockstep (A7), unit calls |
| asm control | every opcode form round-trips through the assembler |
| codemap | merged per-byte map from all traces, WRAM and SPC code folded |
| disasm | raw intake from the map, explicit sizes, data as incbin |
| build | trace changed scripts in parallel, regenerate intake, assemble; deletes outputs first |
| image | 0 differing bytes or exit 1 |
| catalog | routine starts from traces (every CPU), jump tables |
| widths | entry widths per routine |
| worklist | routines fully traced whose callees have C |
| asmdraft / asmfile | traced listing to named asm, headers from the C |
| C drafters | asm to register-level C (65816, coprocessor, SPC); verify on a known routine first |
| hybrid | C to library, address table, abi check |
| t3 | A5 / A7 / qualify per routine |
| gate | the whole validation in one run, from HEAD |
| census | static code nothing names |
| progress | bars and map by bytes, from one classification |
| chunk / prune / randplay | fast, high-coverage gate scripts |
| holes / who | uncovered byte runs per tag; scripts reaching an address |
| precommit / provcheck | header rules, filing, provenance, dashes |

---

## 15. Settle the standard before timing work

One decomp spent the days after 100% making its C **cycle exact**, with every
script 0 master clocks off on all three processors. It then spent two more
days trying to carry that onto a native console. After all that, I ruled it
was never the standard I wanted. Decide this on day one:

| Tier | What it is | How it is proven |
|---|---|---|
| ASM | the decompilation: bit-exact symbolic source; rebuilds the ROM byte for byte | image gate |
| C | the companion effort: behavior exact, each routine's inputs to outputs exactly the original's | A5 + A7 (sections 4.5, 4.6) |
| Enhanced | the C brought to a modern standard (speed independent, wider, smoother) | its own checks; Original stays the record |

This is nativeshvc's preservation standard (docs/nativeshvc.md).

**Cycle exact is not a decompilation standard.** Stating how long the
original's instructions took is writing an emulator out in C, whether that's
`cyc(n)` after each access, coprocessor code-fetch statements or `spc_cyc`. It
was never in the original source. It took ~16,000 statements on the S-CPU and
~9,400 on the coprocessor, and it had to be refitted whenever the platform
under it changed. A static prover for it stalled at well under half the
routines. All of it was removed, and it's kept on a shelf branch.

Some variants were proposed and rejected for the same reason: a boundary call
at every original instruction, the cycle values renamed as "CPU work"
statements, and time attached to hardware accesses.

**Preservation keeps the original's design, flaws included.** If source plays
worse natively because it has no pacing of its own, it's still correct for the
preservation tier. Document the cost, then fix playability as its own step
(sections 16 and 19). Never fix it by quietly changing the preserved C.

**The lockstep harness is still worth building.** Replaying bus cycles is what
proves the C is behavior exact, and that's its job. Just don't make the C
carry the cycles afterward.

In case anyone needs cycle-exact tooling for a harness, here's what worked. On
the S-CPU, a MILP solver over probe deltas took the error from 0.165% to
0.0197% in a day, where fixing by hand ran ~5 minutes a site. It works like
this:

1. Record each `cyc` site's clocks.
2. Cut intervals at call/return pairs matched by LCS.
3. Solve for the least change, with one floor per literal, and weight the
   equations by count.
4. Drop the rows that can't be met and solve again.

For a coprocessor, a walker derived the code-fetch statements from the ROM.
They were never learned from runs. Structured C goes in, and it's at a fixed
point when writing twice changes nothing. Every miss that was left came from
the C not following the original (guessed branch pairings, wrong code tables),
and was fixed at the cause.

## 16. Timing without instruction time

**Find what depends on time.** Some games have a main loop that never waits,
so each frame moves everything a fixed amount however long it took. A game
like that runs at whatever speed its processors managed. Untimed, one ran
29-41% fast, and with no time at all its loop never advances. Check for this
in any game before you remove timing: which loops wait on hardware, and which
ones just run?

The engine has no console speed. If a game's speed came from how long its work
took, it sets that speed in its own code when it's converted. The assembly and
the proven C are still the record of how the original behaved.

**Waits become returns.** The original polled hardware in a lot of places:
vblank, hblank, its own interrupt flags, a coprocessor finishing, the APU
ports, DMA. At each of those, the converted game either returns to the engine
or does its work in `update` or `draw`. Counters the original ticked inside a
wait loop have to come out with the original's values.

## 17. Running the C natively: conversion to the engine

**Don't make a port copy.** The C from the decomp is the game's native form,
converted once to call the engine. A separate port tree drifts, and every fix
has to be made twice. docs/conversion-guide.md is the method, with a worked
example.

**What counts as emulation** is interpreting or simulating the original's
processor or instructions, or modeling a console timeline, in any form. The
engine implements the SNES's documented rules natively. The picture is made on
the GPU, and BRR, Gaussian interpolation and envelopes are codecs and filters.

**bsnes is the reference.** It checks the decomp's C (sections 4.5, 4.6) and
the engine's sound (DSP samples). The engine's picture is native, at the
window's resolution, and isn't held to bsnes. `tools/nshvc-check` compares a
converted game with its ROM. The game never ports or cites bsnes's code.

**The engine doesn't bend for one game.** A difference comes from either the
conversion or the engine, so find out which from evidence. A fix in the engine
is made for every game, and it gets a check of its own.

**Features the hardware didn't have** (widescreen, 60 Hz, touch, shaders)
belong to the game, using the engine's API: any screen size,
`nshvc_screen.aspect`, draw lists and game shaders.

## 18. Plain typed C

Behavior-exact C that comes straight from the asm is shaped like registers. It
has `cpu.a`, `set_p`, flag helpers, and gotos over coprocessor translations.
Making it proper C is a separate phase, and it means typed parameters and
returns, no register file, no gotos, and named work RAM. Here's what worked
and what didn't:

- Finish the job. A mechanical "carried registers" form, where each routine
  takes a copy of the register file, got a meter to 0 while more than half the
  functions were still register shaped. That's a stepping stone, and it isn't
  plain C yet (rule 15).
- Go leaf first. Convert files whose outside callees are already typed. If
  you convert upper files first, they turn into adapter glue.
- Adapters keep the full exit state that callers still read, including
  incidental registers (last vertex, offsets, link register). Dropping them
  made 7 of 23 plays differ. Typed callees called from register code have to
  keep their exit flags.
- Prove each file with an old-vs-new harness. Run the same routine from the
  commit before the conversion and from the new one, side by side, on random
  and curated inputs, with coverage. There's also a whole-tree version, with
  two libraries loaded locally, every routine, and a 1 GB stack thread because
  frame loops recurse. Prove that one fails on a planted defect. Harness stubs
  have to dispatch computed calls for real, or old glue never runs its
  targets.
- The gate sees interrupt frames, and the harness can't. Run the full gate
  before moving main for any change to loops, restarts or glue. One failure
  like that was the carried restart primitive not taking the registers back
  after the original ran. Bisecting subsets of the change found it, at about a
  minute each.
- The build tool's regexes are part of the oracle. Wrapping
  `call_routine(0x...)` in a new form hid the address from the scan that marks
  jump entries, and a noreturn piece then compared 0 frames.
- Turn work RAM into a typed struct in steps. Do names first, generated
  from the asm's `wram.inc` and proven by identical objects. Then do record
  fields. Then generate a `union wram` with static-asserted offsets, and
  accessors that wrap or carry into the next bank exactly as the C did. Audit
  data-bank accesses by logging every bank-relative access over the gate. In
  one game that reached thousands of sites, all but two fixed-bank. A unit
  call with an unrealistic DB isn't evidence of the game's bank.
- A generator for coprocessor code (decode, flow fixpoint, structured
  emitter) produced 0 gotos and passed, but it cost ~7 hours and I had it
  removed. The conversion went on by hand. Scope a generator plainly before
  you start (rule 11), and integrate it in the first hour (rule 12). Its kinds
  of bugs are worth knowing for any GSU translator: delay-slot operands on
  taken branches, inlining past a reassignment, push-then-jump calls, R10 as
  data versus stack, and returns past the caller.
- Parallel batches by many workers didn't pay off here either. One session
  converting files directly, and committing each file as it was verified, did.

## 19. Enhanced mode

A modern mode changes the C, so it's a separate tier beside the preserved one
and never replaces it. Both modes ship, and the original stays the default and
the record. Switch at run time, with a key or a menu. Keep the original mode
byte identical when the enhanced flag is off. Any bus read added in an
enhanced path breaks that, so check it with the original-mode plays.

**Speed independence comes from the game's loop and not from the chips.**
Speeding up the modeled chips to get 60 Hz was rejected, and it also hung the
boot's APU handshake. The game has to tick at a fixed rate and do its own work
on each tick.

**Run the original's whole step and draw between steps.** Say a game steps
once every 6 TV frames. You can't spread each step's change over the ticks in
between, because rules that aren't linear (dead zones, forces acting on
partial state) diverge from the original. In one game an object turned ~3.4x
too slowly.

What works is to run the whole original step every N frames, which is byte
identical to the original's rules at a fixed pace. In the frames between, draw
at j/N of the way from the step's start to its end. Where spreading the change
does match the original, such as a steady rotation at the same rate, keep it.
Expect anything that was tied to load to change. A sequence counted in steps
that the original ran slowly comes out shorter.

**Only free up the work that belongs to the enhancement.** Pace the enhanced
work in the game's own code. Boot, menus, sound uploads and raster interrupts
keep the original's behavior.

**For pictures the game draws itself,** use an `nshvc_draw_list` or a layer
from an `nshvc_image`. Each is drawn on the GPU and has no vblank budget.

**As for order,** do speed independence and widescreen before high-resolution
graphics. The renderer has to draw both the original exactly and high
resolution, with no software raster in the display path.

## 20. Process lessons from the later phases

- Agree on the end state in writing (section 15's table) before a phase
  starts. Most of the waste after 100% was building toward a standard nobody
  wanted.
- Explain before you act when the maintainer questions an approach. Answer
  and stop, and don't make a multi-file change until you agree.
- When peers share one checkout, commit named files only
  (`git commit -- <files>`), never a directory. Agree on file areas per
  session so two never edit the same file. Ask peer sessions directly instead
  of relaying through the maintainer, settle the split with them, and carry
  on.
- Put shelved work on branches. Cycle exact, an old port and a generator
  each went to a named branch, so main stayed clean and the work can still be
  recovered.
- zsh doesn't word-split `$VAR`, so use `${=VAR}`. This caused a false "60
  at 144 Hz" scare and a broken sweep.
- Check the build is fresh before you trust "0 differing". A failed build
  leaves the old binary behind, and a comparison tool once ran a stale one for
  days.
