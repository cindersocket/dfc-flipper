--[[
  pm3_capture_vectors.lua  --  Proxmark3 (Iceman) DESFire lifecycle capture

  Purpose
  -------
  Drive a *real* DESFire card through the full command lifecycle and capture,
  over several runs, everything needed to replay the exchange OFFLINE against
  the DFC emulator (lib/core) as .vec vectors:

    - secure-channel authentication (per key),
    - ChangeKey (PICC and application),
    - application + file creation ("loading files" / "loading keys"),
    - data/record writes and reads,
    - a second round of ChangeKey,
    - DeleteFile / DeleteApplication,
    - FormatPICC (card reset).

  Design goals (from the brief)
  -----------------------------
  * Error tolerant: every step is wrapped; a failure is logged and the script
    CONTINUES, so one run surfaces as many problems as possible at once.
  * Multi-run: repeats the whole lifecycle CONFIG.runs times; each run gets its
    own RF trace, so each authentication's fresh RndA/RndB is captured.
  * Records everything: the RF trace holds every on-air frame (the encrypted
    randoms); the known keys in CONFIG let the offline converter decrypt them to
    cleartext RndA/RndB and emit `inject-random` so the emulator reproduces the
    exact session. A per-run manifest records the ordered steps and results.

  How to run (on the Proxmark3 Iceman client)
  -------------------------------------------
    [usb] pm3 --> script run pm3_capture_vectors
    (place a card on the antenna first; keep it still for the whole run)

  Output (under the pm3 working directory, CONFIG.outdir):
    run<N>.trace     - binary RF trace for run N  (feed to the converter)
    run<N>.json      - manifest: ordered steps, command strings, pass/fail
    session.log      - human-readable running log of all runs

  Offline step (companion, run on a workstation, NOT here):
    tools/pm3_trace_to_vec.py decrypts run<N>.trace with CONFIG.* keys and emits
    lib/core/tests/vectors/.../hardware_*_run<N>.vec using inject-random +
    exchange native-apdu, matching the existing hardware_genuine_*.vec format.

  IMPORTANT: Iceman `hf mfdes` sub-command flags vary between client versions.
  Every command string is built in one place (the STEPS table / cmd helpers)
  so you can adjust flag spelling for your client without touching the engine.
]]--

-----------------------------------------------------------------------
-- CONFIG  --  edit to match your card and the lifecycle you want captured
-----------------------------------------------------------------------
local CONFIG = {
    runs   = 3,                 -- how many full lifecycle passes
    -- MUST be the ABSOLUTE pm3 working directory, with forward slashes.
    -- Why absolute: `trace save -f <name>` resolves a relative name against the
    -- pm3 client dir, but Lua's io.open/os.remove resolve against a DIFFERENT cwd
    -- under ProxSpace. With a relative outdir the per-command trace lands in the
    -- pm3 dir while Lua looks for it elsewhere -> the accumulator stays 0 bytes and
    -- the temp files are never cleaned up. An absolute path makes both agree.
    -- Set this to YOUR pm3 dir (the folder `trace save` reports it saved into).
    outdir = "D:/installed/ProxSpace-master/pm3",
    prefix = "dfc_",            -- dfc_run1.trace, dfc_run1.json, dfc_session.log

    -- Known test keys (all-zero by default). Keep these in sync with the
    -- picc-key / app-key lines the offline converter writes into each .vec,
    -- because replay needs the SAME keys to reproduce the session.
    -- Virgin factory EV3. `hf mfdes info` labels the master key 2TDEA, but an
    -- all-zero 2TDEA key is cryptographically single-DES, and a capture run proved
    -- `-t des` with an 8-byte zero key authenticates (0x1A) AND change-keys on this
    -- card -- so we use that proven path. The app below is still created with AES
    -- keys (the app crypto type is independent of the PICC master key type).
    picc_keyno = 0,
    picc_algo  = "des",                                   -- des | 2tdea | 3tdea | aes
    picc_key   = "0000000000000000",                      -- 8 bytes (proven on-card)
    picc_key_new = "0000000000000001",                    -- 8 bytes, for ChangeKey

    app_aid    = "010203",
    app_ks1    = "0F",          -- AppKeySettings1 (change-key access, config)
    app_ks2    = "85",          -- AppKeySettings2: AES (0x80) | 5 keys
    app_keyno  = 0,
    app_algo   = "aes",
    app_key    = "00000000000000000000000000000000",
    app_key_new = "00000000000000000000000000000002",

    -- Files to create/write inside the application.
    files = {
        { fid = "00", kind = "standard", size = "000020", ar = "EEEE",
          data = "00112233445566778899AABBCCDDEEFF00112233" },
        { fid = "01", kind = "backup",   size = "000010", ar = "EEEE",
          data = "A0A1A2A3A4A5A6A7A8A9AAABACADAEAF" },
        { fid = "02", kind = "value",    lower = "00000000", upper = "000003E8",
          value = "00000064", ar = "EEEE" },
    },

    stop_card_removed = false,  -- keep going even if a run loses the field
}

-----------------------------------------------------------------------
-- small helpers
-----------------------------------------------------------------------
local function now_ts()
    return os.date("%Y%m%d-%H%M%S")
end

local function ensure_dir(dir)
    if dir == nil or dir == "." or dir == "" then return end -- flat: cwd, nothing to make
    -- Best effort only; output defaults to the cwd so this is not relied upon.
    os.execute('mkdir "' .. dir .. '" 2>nul')   -- Windows
    os.execute('mkdir -p "' .. dir .. '" 2>/dev/null') -- POSIX
end

-- Build an output path honouring the flat-cwd default + filename prefix.
local function out_path(name)
    local dir = CONFIG.outdir
    if dir == nil or dir == "." or dir == "" then
        return (CONFIG.prefix or "") .. name
    end
    return dir .. "/" .. (CONFIG.prefix or "") .. name
end

local function append_file(path, text)
    local f = io.open(path, "a")
    if f then f:write(text); f:close() end
end

local function write_file(path, text)
    local f = io.open(path, "w")
    if f then f:write(text); f:close() end
end

local function json_escape(s)
    return (tostring(s):gsub('\\', '\\\\'):gsub('"', '\\"'):gsub('\n', '\\n'))
end

-----------------------------------------------------------------------
-- per-command trace accumulation
-----------------------------------------------------------------------
-- Each `hf mfdes` sub-command OVERWRITES the device/client trace buffer, so a
-- single `trace save` at the end of the run captures only the LAST command (an
-- --inspect of an early capture showed exactly one command: its self-auth +
-- FormatPICC). To get the whole lifecycle we clear the buffer before every
-- command and append that command's trace to a per-run accumulator right after.
-- pm3 .trace files are bare tracelog records with no global header, so plain
-- byte-concatenation yields one valid trace the converter reads unchanged.
local function capture_step_trace(ctx, idx)
    if not ctx.trace_accum then return end
    local tmp = out_path(string.format("run%d_s%03d_tmp.trace", ctx.run, idx))
    pcall(function() core.console("trace save -f " .. tmp) end)
    local fin = io.open(tmp, "rb")
    if fin then
        local data = fin:read("*a"); fin:close()
        if data and #data > 0 then
            local fout = io.open(ctx.trace_accum, "ab")
            if fout then fout:write(data); fout:close() end
        end
    end
    os.remove(tmp)
end

-----------------------------------------------------------------------
-- step runner: never aborts, always records
-----------------------------------------------------------------------
-- ctx = { run, steps = {}, ok = 0, fail = 0, log_path, trace_accum }
local function run_step(ctx, name, cmd)
    local line = string.format("[run %d] %-28s | %s", ctx.run, name, cmd)
    append_file(ctx.log_path, line .. "\n")

    -- Clear the buffer so this command's frames are isolated, then run it. The
    -- high-level command refills the buffer; we append it to the accumulator.
    pcall(function() core.console("trace clear") end)

    -- core.console returns 0 on success on Iceman; wrap in pcall so a Lua-level
    -- error (bad command, client quirk) still does not stop the lifecycle.
    local ok, ret = pcall(function() return core.console(cmd) end)
    local success = ok and (ret == nil or ret == 0)

    ctx.steps[#ctx.steps + 1] = {
        name = name, cmd = cmd, pcall_ok = ok, ret = ret, success = success,
    }
    capture_step_trace(ctx, #ctx.steps)

    append_file(ctx.log_path,
        string.format("          -> pcall_ok=%s ret=%s%s\n",
            tostring(ok), tostring(ret), success and "" or "  <<< STEP FAILED"))

    if success then ctx.ok = ctx.ok + 1 else ctx.fail = ctx.fail + 1 end
    return success
end

-----------------------------------------------------------------------
-- command builders (one place to adjust for your Iceman version)
-----------------------------------------------------------------------
local C = CONFIG
local function cmd_select_picc()   return "hf mfdes selectapp --aid 000000" end
local function cmd_auth_picc()     return string.format("hf mfdes auth -v --aid 000000 -n %d -t %s -k %s", C.picc_keyno, C.picc_algo, C.picc_key) end
local function cmd_format()        return "hf mfdes formatpicc" end
local function cmd_getappids()     return "hf mfdes getaids" end
local function cmd_createapp()     return string.format("hf mfdes createapp --aid %s --ks1 %s --ks2 %s", C.app_aid, C.app_ks1, C.app_ks2) end
local function cmd_selectapp()     return string.format("hf mfdes selectapp --aid %s", C.app_aid) end
local function cmd_auth_app()      return string.format("hf mfdes auth -v --aid %s -n %d -t %s -k %s", C.app_aid, C.app_keyno, C.app_algo, C.app_key) end
local function cmd_getfileids()    return string.format("hf mfdes getfileids --no-auth --aid %s", C.app_aid) end
local function cmd_changekey_picc()return string.format("hf mfdes changekey -v --aid 000000 -n %d -t %s -k %s --newkey %s --newalgo %s", C.picc_keyno, C.picc_algo, C.picc_key, C.picc_key_new, C.picc_algo) end
local function cmd_changekey_app() return string.format("hf mfdes changekey -v --aid %s -n %d -t %s -k %s --newkey %s --newalgo %s", C.app_aid, C.app_keyno, C.app_algo, C.app_key, C.app_key_new, C.app_algo) end
local function cmd_deleteapp()     return string.format("hf mfdes deleteapp --aid %s", C.app_aid) end

local function cmd_createfile(f)
    -- Flags verified against the Iceman source (client/src/cmdhfmfdes.c, master):
    --   createfile:      --aid --fid --size --rawrights (2-byte hex) [--backup]
    --   createvaluefile: --aid --fid --lower --upper --value --rawrights
    -- Access rights are --rawrights, NOT --ar. A Backup file is createfile with
    -- the --backup flag (there is no createbackupfile subcommand).
    -- IMPORTANT: every `hf mfdes` sub-command is STATELESS in Iceman -- it
    -- re-selects and re-authenticates on its own; the standalone auth step above
    -- does NOT carry over. With no -k/-t passed, Iceman tries a default-algo auth
    -- (DES) against the AES app key and the PICC rejects it. The app key settings
    -- here are ks1=0x0F (bit2 = free create/delete) and the files use ar=EEEE
    -- (free read/write), so these operations need no authentication: --no-auth.
    if f.kind == "value" then
        return string.format("hf mfdes createvaluefile --no-auth --aid %s --fid %s --lower %s --upper %s --value %s --rawrights %s",
            C.app_aid, f.fid, f.lower, f.upper, f.value, f.ar)
    elseif f.kind == "backup" then
        return string.format("hf mfdes createfile --no-auth --aid %s --fid %s --size %s --rawrights %s --backup",
            C.app_aid, f.fid, f.size, f.ar)
    else
        return string.format("hf mfdes createfile --no-auth --aid %s --fid %s --size %s --rawrights %s",
            C.app_aid, f.fid, f.size, f.ar)
    end
end
local function cmd_writefile(f)
    if f.kind == "value" then return nil end
    -- write: --aid --fid -o/--offset (3-byte hex) -d/--data (verified vs Iceman
    -- source). A BACKUP file writes to a shadow buffer and must be committed, or
    -- the read-back returns the old data; --commit does that (auto mode would also
    -- set it, but we are explicit). Standard files write through, no commit.
    local commit = (f.kind == "backup") and " --commit" or ""
    return string.format("hf mfdes write --no-auth --aid %s --fid %s --offset 000000 -d %s%s",
        C.app_aid, f.fid, f.data, commit)
end
local function cmd_readfile(f)
    if f.kind == "value" then
        -- value-file read is `hf mfdes value` with --op get (the default; there is
        -- no getvalue subcommand). -o/--op choices: get/credit/limcredit/debit/clear.
        return string.format("hf mfdes value --no-auth --aid %s --fid %s --op get", C.app_aid, f.fid)
    end
    return string.format("hf mfdes read --no-auth --aid %s --fid %s", C.app_aid, f.fid)
end
local function cmd_deletefile(f)   return string.format("hf mfdes deletefile --no-auth --aid %s --fid %s", C.app_aid, f.fid) end

-----------------------------------------------------------------------
-- the full lifecycle for one run
-----------------------------------------------------------------------
local function lifecycle(ctx)
    -- 0. start from a clean PICC so the run is reproducible
    run_step(ctx, "select-picc",      cmd_select_picc())
    run_step(ctx, "auth-picc",        cmd_auth_picc())
    run_step(ctx, "format-picc",      cmd_format())

    -- 1. secure channel + create application ("load" the app)
    run_step(ctx, "select-picc",      cmd_select_picc())
    run_step(ctx, "auth-picc",        cmd_auth_picc())
    run_step(ctx, "get-app-ids",      cmd_getappids())
    run_step(ctx, "create-app",       cmd_createapp())

    -- 2. authenticate into the app and load files + keys
    run_step(ctx, "select-app",       cmd_selectapp())
    run_step(ctx, "auth-app",         cmd_auth_app())
    for _, f in ipairs(C.files) do
        run_step(ctx, "create-file-" .. f.fid, cmd_createfile(f))
    end
    run_step(ctx, "get-file-ids",     cmd_getfileids())
    for _, f in ipairs(C.files) do
        local w = cmd_writefile(f)
        if w then run_step(ctx, "write-file-" .. f.fid, w) end
    end
    for _, f in ipairs(C.files) do
        run_step(ctx, "read-file-" .. f.fid, cmd_readfile(f))
    end

    -- 3. change keys (app then PICC), re-authenticating as needed
    run_step(ctx, "change-app-key",   cmd_changekey_app())
    run_step(ctx, "select-picc",      cmd_select_picc())
    run_step(ctx, "auth-picc",        cmd_auth_picc())
    run_step(ctx, "change-picc-key",  cmd_changekey_picc())

    -- 4. teardown: delete files, delete application
    run_step(ctx, "select-app",       cmd_selectapp())
    run_step(ctx, "auth-app",         string.format("hf mfdes auth -v --aid %s -n %d -t %s -k %s", C.app_aid, C.app_keyno, C.app_algo, C.app_key_new))
    for _, f in ipairs(C.files) do
        run_step(ctx, "delete-file-" .. f.fid, cmd_deletefile(f))
    end
    run_step(ctx, "select-picc",      cmd_select_picc())
    run_step(ctx, "auth-picc-new",    string.format("hf mfdes auth -v --aid 000000 -n %d -t %s -k %s", C.picc_keyno, C.picc_algo, C.picc_key_new))
    run_step(ctx, "delete-app",       cmd_deleteapp())

    -- 5. reset the card back to factory for the next run
    run_step(ctx, "format-picc-final", cmd_format())
end

-----------------------------------------------------------------------
-- manifest writer (JSON; the converter reads step order + results)
-----------------------------------------------------------------------
local function write_manifest(ctx, path)
    local parts = {}
    parts[#parts+1] = "{\n"
    parts[#parts+1] = string.format('  "run": %d,\n', ctx.run)
    parts[#parts+1] = string.format('  "timestamp": "%s",\n', ctx.ts)
    parts[#parts+1] = string.format('  "ok": %d,\n  "fail": %d,\n', ctx.ok, ctx.fail)
    -- Emit the post-ChangeKey keys too, so the offline converter can recover the
    -- teardown auths (which run with the NEW keys) and not just the initial ones.
    parts[#parts+1] = string.format(
        '  "picc_key": "%s",\n  "app_key": "%s",\n  "picc_key_new": "%s",\n  "app_key_new": "%s",\n',
        C.picc_key, C.app_key, C.picc_key_new, C.app_key_new)
    parts[#parts+1] = '  "steps": [\n'
    for i, s in ipairs(ctx.steps) do
        parts[#parts+1] = string.format(
            '    {"i": %d, "name": "%s", "cmd": "%s", "success": %s}%s\n',
            i, json_escape(s.name), json_escape(s.cmd), tostring(s.success),
            i < #ctx.steps and "," or "")
    end
    parts[#parts+1] = "  ]\n}\n"
    write_file(path, table.concat(parts))
end

-----------------------------------------------------------------------
-- main
-----------------------------------------------------------------------
local function main()
    ensure_dir(CONFIG.outdir)
    local session_log = out_path("session.log")
    append_file(session_log, string.format("\n==== capture session %s (%d runs) ====\n", now_ts(), CONFIG.runs))
    -- NOTE: Iceman `hf mfdes` returns 0 even when an operation fails (it only
    -- prints [-] ...), so the ok/fail tallies below are indicative, not truth.
    -- The authoritative artefact is the saved RF trace; judge success from it
    -- and from the console, not from ok=/fail=.

    local grand_ok, grand_fail = 0, 0
    for run = 1, CONFIG.runs do
        local trace_path = out_path(string.format("run%d.trace", run))
        local ctx = {
            run = run, steps = {}, ok = 0, fail = 0,
            ts = now_ts(), log_path = session_log, trace_accum = trace_path,
        }
        append_file(session_log, string.format("\n-- run %d --\n", run))

        -- Truncate the per-run accumulator; run_step appends each command's trace
        -- (the buffer only ever holds the latest command, so we save per-command).
        do local f = io.open(trace_path, "wb"); if f then f:close() end end

        lifecycle(ctx)

        -- the manifest records the ordered steps + known keys for the converter
        write_manifest(ctx, out_path(string.format("run%d.json", run)))

        -- Report the accumulated trace size: with per-command accumulation this
        -- should be several KB. If it is still ~300 B, only one command's frames
        -- were captured and the accumulation is NOT working -- stop and investigate.
        local tsize = 0
        do local f = io.open(trace_path, "rb"); if f then tsize = f:seek("end"); f:close() end end
        append_file(session_log, string.format("-- run %d done: ok=%d fail=%d, trace=%s (%d bytes) --\n",
            run, ctx.ok, ctx.fail, trace_path, tsize))
        print(string.format("[pm3_capture] run %d: ok=%d fail=%d  trace=%s  (%d bytes)",
            run, ctx.ok, ctx.fail, trace_path, tsize))
        grand_ok = grand_ok + ctx.ok
        grand_fail = grand_fail + ctx.fail
    end

    local summary = string.format("==== session total: ok=%d fail=%d across %d runs ====\n", grand_ok, grand_fail, CONFIG.runs)
    append_file(session_log, summary)
    print("[pm3_capture] " .. summary)
    print("[pm3_capture] next: run tools/pm3_trace_to_vec.py on " .. out_path("run*.trace") .. " to emit .vec")
end

main()
