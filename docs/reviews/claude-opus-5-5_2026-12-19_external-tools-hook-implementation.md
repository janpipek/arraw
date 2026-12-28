# Review: external-tools hook implementation (steps B0 to B11)

## B0 — ADR 063 for the external-tool hook (round 1)

Scope: the untracked `docs/adr/063-external-tools-run-on-exported-frames-and-their-result-is-imported.md`
(no tracked changes), checked against `docs/ideas/external-tools-hook-plan.md`, `export-batch-plan.md`,
ADR 062, ADR 060 and the code they cite. `external-tools-plan.md` already points step 1 at the hook
plan, so leaving it untouched is correct. The ADR follows every user answer of 2026-12-19:
temp-location working folder with a free-space check that is kept on failure, `tool list|show|run`,
B10b dialog, Adobe RGB 16-bit, linear base look, Ingredients plus derivedBy, sidecar rule of ADR 062.
The three alternatives the plan requires are there. No code changed, so CLAUDE.md code-style rules
do not apply.

Findings, most severe first:

1. **Medium: copying the reference's Exposure onto `linear` frames makes them darker by the
   reference look's baseline, and the ADR does not say so.** ADR 060: "Standard at `e` equals
   Linear at `e + b`", and Exposure is "relative to `b`". Section 2 resets frames to `linear`
   (0 EV) and copies the reference's `Exposure` value as it is. So a RAW frame comes out `b` stops
   darker than the reference looks in the app, and so does the result, which opens as a TIFF with no
   base look to add the gain back. The alternative text ("`linear` leaves the tone for the result")
   only covers the curve, not the gain. Options: (a) frames get `e_ref + b_ref` (keep the brightness,
   drop only the curve); (b) keep `e_ref` and document the darker result as intended; (c) a linear
   variant that keeps the baseline. The user needs to choose before B4.
2. **Medium: "exposure matched" claims too much, and the panorama template relies on it.** Copying
   the reference's Exposure *slider* matches brightness only when every shot was taken at the same
   camera exposure (manual mode). With auto exposure, frames differ by their EV, and Arraw does not
   compensate for that. The Hugin template then leaves out photometric optimisation
   (`autooptimiser -p -l -s`, no `-m`) "since Arraw … matched the exposure". So seams will show on
   auto-exposed series. Options: say in the ADR that matching assumes a constant camera exposure;
   compensate frames by their EV difference from the reference in `toolFrame`; or keep `-m` in the
   built-in.
3. **Medium: a stale sidecar can attach to a new result.** `uniquePath` only checks whether the
   `.tif` exists. Suppose the user deletes `IMG_1234-pano.tif` but its `IMG_1234-pano.xmp` stays.
   The next run picks the free name `IMG_1234-pano.tif`, and `writeSidecarProvenance` "patches its
   own keys, keeping everything else". The new result then gets the old develop settings and
   snapshots, which breaks "imported with default settings" (section 4). The ADR should say how this
   is handled: either treat a name as taken when its `sidecarPath` exists, or have the result write
   a fresh sidecar instead of patching.
4. **Medium: `cmd /c` brings shell parsing back for Windows scripts, and the ADR does not say so.**
   Section 1 says "no shell" and "Nothing else uses `cmd`". But every argument passed to
   `cmd /c script.bat …` is parsed by `cmd`: `%VAR%`, `^`, `&`, `|`. That includes `{workdir}` (the
   user profile's temp path, or a `workRoot` set by the user) and the user's literal arguments. The
   claim that a `.bat` "cannot be started without a shell" is also not exact: `CreateProcess`
   starts it through `cmd` on its own, which is the "BatBadBut" problem. The ADR should name the
   risk and pick an option: reject `cmd`-special characters in arguments of a `cmd` step, escape
   them in a known way, or document the limitation. Passing frames as names relative to the
   working folder (see 9) makes the attack surface smaller.
5. **Low/Medium: the frames' `ExportSpec` is left open, and the defaults do the wrong thing.**
   Frames need `useSidecars = true` (their own lens, noise reduction and demosaic come from the
   sidecar). But `ExportSpec` documents that reading the sidecar also carries descriptive metadata,
   which section 2 excludes. And a `MarksFilter` the batch applies could silently skip a rejected
   frame and drop it from the stack. The ADR should fix the spec: sidecars read, `snapshot` none
   (the saved recipe), filter "all", metadata the capture group only, no sidecars written into the
   working folder.
6. **Low: the cross-file-system move is untested and depends on Qt internals.** Since the
   temp-location decision, the move in section 4 is cross-device by default. The "never replaces"
   guarantee then depends on how `QFile::rename` copies when it falls back: it pre-checks, copies to
   a temporary file, then renames. That is not documented API. The B7 tests will very likely keep
   both the sources and the temp folder under `/tmp`, so the cross-device path never runs. Options:
   specify the move as "copy to a hidden temporary name in the destination folder, then a
   same-file-system no-replace rename" (Arraw's own code, testable), and/or add a B7 case where the
   working root is on another file system, or a seam that forces the fallback.
7. **Low: the free-space check is too loose to work as a guarantee.** "w×h×6 per frame with a
   margin" leaves the margin undefined. `nona` intermediates (RGBA16, canvas-sized layers) and
   `enblend`'s output can be several times the frames. Moving the result also needs space in the
   *source* folder's file system, which is not checked. Options: name a factor per tool kind (for
   example 3× for panoramas, 2× for stacks); also check the destination for the expected result
   size; or call the check best-effort.
8. **Low: placeholder grammar gaps.**
   - There is no way to escape a literal `{`: any `{…}` that is not a placeholder makes the tool
     invalid, so arguments like `-p '${Model}'` (exiftool) or format strings cannot be written.
     Suggest `{{` / `}}`.
   - `{files:PATTERN}` that matches no file: an empty expansion, or a failure naming the step?
     Not specified.
   - Custom tool suffix: section 1 gives a tool a stored "result suffix" that is validated, but
     section 4 says custom results use `-<slug of the tool name>`. Which one wins needs to be stated.
9. **Low: whether `{inputs}`/`{first}`/`{output}` are absolute is not specified.** The working
   folder is the current directory, so relative names (`frame-001.tif`) would avoid non-ASCII and
   space problems in tools with weak Unicode handling on Windows (older Hugin builds), and the `cmd`
   problem in 4. Pick one and write it down.
10. **Low: cancel and keep-on-failure details.** It is not said whether a cancelled run keeps or
    deletes the working folder. On many Linux systems `/tmp` is a tmpfs that is emptied at reboot,
    or is cleaned by `systemd-tmpfiles`, so a log "kept on failure" may disappear. Worth one line in
    the Consequences, with `workRoot` as the fix.
11. **Nit: internal inconsistencies.**
    - Consequences: "Two more places hold a Renderer's device … (the export phase of a run and the
      export queue)". The export queue comes from ADR 062. Section 7 has it right ("a third GPU
      device besides the preview's and the export queue's").
    - The CLI drops the plan's `path` subcommand. That matches user answer 3, but B8 in the plan
      still lists `path` and the old `external-tool` name and tests. Reconcile B8 (and B10, which
      still says *Edit Tools File…* is the only editor) before those steps start.
    - The plan's Decisions table, working-folder row and Risks ("folder is beside the sources",
      "folder watcher noise") still describe the superseded hidden folder. The answers section
      outranks them, but the stale text will mislead later step agents.

Verdict: the ADR is faithful to the plan and to the user's answers, and it is well structured.
Settle items 1 to 4 (two of them need the user to decide) before B4, B5 and B7 are built on it.
The rest are clarifications.
