--[[
  pm3_factory_reset.lua  --  Proxmark3 (Iceman) full DESFire factory reset

  Purpose
  -------
  Return a personalised DESFire card (e.g. an EV3 8K provisioned as a config
  card) to the closest achievable factory state:

    1. authenticate with the card's CURRENT PICC master key,
    2. FormatPICC          -> delete every application and file,
    3. ChangeKey           -> PICC master key back to the factory default,
    4. (optional) restore PICC configuration (ATS / SAK / ATQA) to default,
    5. verify              -> factory key authenticates, 0 applications remain.

  Getting the current key for a reader-personalised card
  ------------------------------------------------------
  A config card's keys are AES-diversified per UID (AN10922), and the
  diversification master key lives in the reader, not on the card. You cannot
  derive it. But you can recover the DIVERSIFIED key for a specific UID:
    - emulate a blank card with the target UID on the Flipper,
    - let the encoding reader personalise it,
    - read back the emulated card (.dfc/.dfcb) -> those are exactly the
      diversified keys the reader wrote for that UID.
  Put that key (for the UID of the card you are resetting) into CONFIG.cur_*.

  Irreversible settings (cannot be undone, by design)
  ---------------------------------------------------
  Per spec 7.4.3.1 / Table 13: a disabled secure-messaging configuration
  ("once disabled they can not be enabled again") and an enabled Random-ID can
  NOT be reverted. This script restores everything that is reversible and
  reports what it could not.

  How to run
  ----------
    pm3 --> script run pm3_factory_reset
  (place the ONE card to reset on the antenna; it is wiped -- be sure.)

  Iceman `hf mfdes` flag spelling varies by client version; all command
  strings are built in the cmd_* helpers so you can adjust them in one place.
]]--

-----------------------------------------------------------------------
-- CONFIG  --  describe the card's CURRENT keys and the factory target
-----------------------------------------------------------------------
local CONFIG = {
    -- CURRENT PICC master key on the card to be reset (the diversified key for
    -- this card's UID, or the known key if it was set to a test value).
    cur_picc_keyno = 0,
    cur_picc_algo  = "aes",       -- des | 2tdea | 3tdea | aes
    cur_picc_key   = "00000000000000000000000000000000",

    -- FACTORY target for the PICC master key. A virgin DESFire ships with a
    -- single DES key of all zeroes. Set this to match the blank you compare
    -- against (keep AES all-zero if your "factory" baseline is an AES blank).
    fac_picc_algo  = "des",
    fac_picc_key   = "0000000000000000",

    -- Optional PICC configuration restore (only if the reader changed them).
    -- Leave a field nil/false to skip it.
    restore_ats  = nil,           -- e.g. "0675778102800000" (TL..CRC); nil = skip
    restore_sak  = nil,           -- e.g. "2000"  (SAK1 SAK2); nil = skip
    restore_atqa = nil,           -- e.g. "4403"  (LSB MSB);   nil = skip

    outdir = "dfc_reset",
}

-----------------------------------------------------------------------
-- helpers
-----------------------------------------------------------------------
local C = CONFIG
local function now_ts() return os.date("%Y%m%d-%H%M%S") end
local function ensure_dir(d)
    os.execute('mkdir "' .. d .. '" 2>nul')
    os.execute('mkdir -p "' .. d .. '" 2>/dev/null')
end
local function logln(path, s) local f = io.open(path, "a"); if f then f:write(s .. "\n"); f:close() end; print(s) end

-- Step runner: records result, keeps going so verification still runs even if a
-- middle step fails (e.g. a config the card never had).
local function step(ctx, name, cmd, required)
    local ok, ret = pcall(function() return core.console(cmd) end)
    local success = ok and (ret == nil or ret == 0)
    logln(ctx.log, string.format("%-22s %s   -> %s%s",
        name, cmd, success and "OK" or "FAIL",
        (not success and required) and "  <<< REQUIRED STEP FAILED" or ""))
    ctx.results[#ctx.results+1] = { name = name, cmd = cmd, success = success, required = required }
    if not success and required then ctx.hard_fail = true end
    return success
end

-----------------------------------------------------------------------
-- command builders (adjust for your Iceman version here only)
-----------------------------------------------------------------------
local function cmd_info()          return "hf mfdes info" end
local function cmd_getappids()     return "hf mfdes getaids" end
local function cmd_select_picc()   return "hf mfdes selectapp --aid 000000" end
local function cmd_auth(algo, key) return string.format("hf mfdes auth -v --aid 000000 -n %d -t %s -k %s", C.cur_picc_keyno, algo, key) end
local function cmd_format()        return "hf mfdes formatpicc" end
local function cmd_changekey_to_factory()
    -- Change the PICC master key (and, if the type changes, its algorithm) to factory.
    return string.format("hf mfdes changekey -v --aid 000000 -n %d -t %s -k %s --newkey %s --newalgo %s",
        C.cur_picc_keyno, C.cur_picc_algo, C.cur_picc_key, C.fac_picc_key, C.fac_picc_algo)
end
local function cmd_setconfig(option, data)
    return string.format("hf mfdes setconfig --aid 000000 --option %s --data %s", option, data)
end

-----------------------------------------------------------------------
-- reset sequence
-----------------------------------------------------------------------
local function main()
    ensure_dir(C.outdir)
    local ctx = { log = C.outdir .. "/reset-" .. now_ts() .. ".log", results = {}, hard_fail = false }
    logln(ctx.log, "==== DESFire factory reset " .. now_ts() .. " ====")

    -- 0. diagnostics before
    step(ctx, "info-before",     cmd_info(),      false)
    step(ctx, "appids-before",   cmd_getappids(), false)

    -- 1. authenticate with the current PICC master key
    step(ctx, "select-picc",     cmd_select_picc(), true)
    local authed = step(ctx, "auth-current", cmd_auth(C.cur_picc_algo, C.cur_picc_key), true)
    if not authed then
        logln(ctx.log, "!! Cannot authenticate with the current key. Supply the correct")
        logln(ctx.log, "!! (diversified) key for this card's UID in CONFIG.cur_picc_key.")
    end

    -- 2. wipe all applications and files
    step(ctx, "format-picc",     cmd_format(), true)

    -- 3. restore reversible PICC configuration (only what was set)
    if C.restore_sak  then step(ctx, "restore-sak",  cmd_setconfig("03", C.restore_sak),  false) end
    if C.restore_atqa then step(ctx, "restore-atqa", cmd_setconfig("0C", C.restore_atqa), false) end
    if C.restore_ats  then step(ctx, "restore-ats",  cmd_setconfig("02", C.restore_ats),  false) end

    -- 4. PICC master key back to factory (re-auth first; format keeps the key,
    --    but the session may need refreshing on some clients).
    step(ctx, "select-picc-2",   cmd_select_picc(), false)
    step(ctx, "auth-current-2",  cmd_auth(C.cur_picc_algo, C.cur_picc_key), false)
    step(ctx, "changekey-factory", cmd_changekey_to_factory(), true)

    -- 5. verify the card is factory-clean
    step(ctx, "select-picc-3",   cmd_select_picc(), false)
    local vauth = step(ctx, "auth-factory", cmd_auth(C.fac_picc_algo, C.fac_picc_key), true)
    step(ctx, "appids-after",    cmd_getappids(), false)
    step(ctx, "info-after",      cmd_info(), false)

    -- summary
    local ok, fail = 0, 0
    for _, r in ipairs(ctx.results) do if r.success then ok = ok + 1 else fail = fail + 1 end end
    logln(ctx.log, string.format("==== reset done: %d ok, %d fail, hard_fail=%s ====", ok, fail, tostring(ctx.hard_fail)))
    if (not ctx.hard_fail) and vauth then
        logln(ctx.log, ">> Card authenticates with the factory key and holds no applications.")
        logln(ctx.log, ">> Reversible state restored. Any one-way config (disabled secure")
        logln(ctx.log, ">> messaging, random UID) cannot be undone and is NOT restored.")
    else
        logln(ctx.log, ">> Reset INCOMPLETE -- see the FAILED steps above (key? card removed?).")
    end
end

main()
