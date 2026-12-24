-- QuetzUI Quick Cross-Bar & Adaptive/Sequence Macro Engine
-- Decoupled subsystems: Schema, Marks, CombatTracker, Conditions, Resolvers, Templates, Persistence.

local M = {}

M.NUM_SETS   = 4
M.NUM_SLOTS  = 8
M.MAX_STEPS  = 10
M.MAX_RULES  = 10

-- Slot indices (1..8): Left D-Pad cross (1..4), Right Face cross (5..8)
M.SLOT_LABELS = { 'D-Up', 'D-Right', 'D-Down', 'D-Left', 'Y', 'B', 'A', 'X' }

-- ---------------------------------------------------------------------------
-- Dependencies & persisted state
-- ---------------------------------------------------------------------------
local deps = {
    addon_path = '',
    res        = nil,
    say        = function(_) end,
    get_target_id = function() return 0 end,
}

local qb_file = ''
local config = nil
local config_ver = 1
local dirty = true

-- Runtime registries
local Marks = { id = 0, name = '' }

local Combat = {
    enemy_readying_tp = {}, -- [mob_id] = { action = str, expires = clock }
    enemy_casting     = {}, -- [mob_id] = { action = str, expires = clock }
    enemy_buffed      = {}, -- [mob_id] = { buff = str, expires = clock }
    seq_state         = {}, -- [set][slot] = { step = 1, last_t = 0, last_tid = 0 }
    last_target_id    = 0,
}

-- Cached resource lookup maps (built lazily in init)
local SPELL_BY_NAME = {}
local JA_BY_NAME    = {}
local WS_BY_NAME    = {}
local SPELL_RECAST_ID_BY_NAME = {}
local JA_RECAST_ID_BY_NAME    = {}
local BUFF_ID_BY_NAME         = {}

-- Curated smart-resolver catalogs (checked against player's actually learned actions)
local HEAL_CATALOG = {
    -- { kind, name, power, cost, is_tp, element }
    { kind = 'spell', name = 'Pollen',            power = 90,   cost = 8,   is_tp = false, element = 2 },
    { kind = 'spell', name = 'Cure',              power = 90,   cost = 8,   is_tp = false, element = 6 },
    { kind = 'spell', name = 'Wild Carrot',       power = 210,  cost = 37,  is_tp = false, element = 2 },
    { kind = 'spell', name = 'Cure II',           power = 210,  cost = 24,  is_tp = false, element = 6 },
    { kind = 'spell', name = 'Cure III',          power = 410,  cost = 46,  is_tp = false, element = 6 },
    { kind = 'spell', name = 'Magic Fruit',       power = 540,  cost = 72,  is_tp = false, element = 6 },
    { kind = 'spell', name = 'Plenilune Embrace', power = 580,  cost = 106, is_tp = false, element = 6 },
    { kind = 'spell', name = 'Cure IV',           power = 680,  cost = 88,  is_tp = false, element = 6 },
    { kind = 'spell', name = 'Cure V',            power = 1020, cost = 135, is_tp = false, element = 6 },
    { kind = 'spell', name = 'White Wind',        power = 900,  cost = 145, is_tp = false, element = 2 },
    { kind = 'spell', name = 'Cure VI',           power = 1480, cost = 227, is_tp = false, element = 6 },
    { kind = 'ja',    name = 'Curing Waltz',      power = 130,  cost = 200, is_tp = true,  element = 6 },
    { kind = 'ja',    name = 'Curing Waltz II',   power = 290,  cost = 350, is_tp = true,  element = 6 },
    { kind = 'ja',    name = 'Curing Waltz III',  power = 540,  cost = 500, is_tp = true,  element = 6 },
    { kind = 'ja',    name = 'Curing Waltz IV',   power = 920,  cost = 650, is_tp = true,  element = 6 },
    { kind = 'ja',    name = 'Curing Waltz V',    power = 1280, cost = 800, is_tp = true,  element = 6 },
}

local DISPEL_CATALOG = {
    { kind = 'spell', name = 'Dispel',          cost = 25, element = 7 },
    { kind = 'spell', name = 'Blank Gaze',      cost = 25, element = 6 },
    { kind = 'spell', name = 'Geist Wall',      cost = 35, element = 7 },
    { kind = 'spell', name = 'Magic Finale',    cost = 0,  element = 6 },
    { kind = 'spell', name = 'Voracious Trunk', cost = 47, element = 2 },
    { kind = 'spell', name = 'Dispelga',        cost = 50, element = 7 },
}

local STUN_CATALOG = {
    { kind = 'spell', name = 'Sudden Lunge',     cost = 18,  is_tp = false, element = 2 },
    { kind = 'spell', name = 'Stun',             cost = 25,  is_tp = false, element = 4 },
    { kind = 'spell', name = 'Head Butt',        cost = 12,  is_tp = false, element = 3 },
    { kind = 'ja',    name = 'Violent Flourish', cost = 0,   is_tp = false, element = 4 },
    { kind = 'ja',    name = 'Weapon Bash',      cost = 0,   is_tp = false, element = 7 },
    { kind = 'ja',    name = 'Shield Bash',      cost = 0,   is_tp = false, element = 6 },
    { kind = 'spell', name = 'Temporal Shift',   cost = 48,  is_tp = false, element = 4 },
    { kind = 'spell', name = 'Frypan',           cost = 65,  is_tp = false, element = 0 },
    { kind = 'spell', name = 'Tail Slap',        cost = 77,  is_tp = false, element = 3 },
    { kind = 'ws',    name = 'Leg Sweep',        cost = 1000,is_tp = true,  element = 4 },
    { kind = 'ws',    name = 'Flat Blade',       cost = 1000,is_tp = true,  element = 4 },
}

local PREFERRED_WS = {
    'Savage Blade', 'Chant du Cygne', 'Expiacion', 'Sanguine Blade',
    'Requiescat', 'Judgment', 'Black Halo', 'Rudra\'s Storm',
    'Evisceration', 'Torcleaver', 'Resolution', 'Upheaval',
    'Kasha', 'Shoha', 'Fudo', 'Victory Smite', 'Howling Fist',
}

local PREFERRED_BUFF_LINES = {
    haste   = { { 'spell', 'Erratic Flutter' }, { 'spell', 'Haste II' }, { 'spell', 'Haste' }, { 'ja', 'Haste Samba' } },
    phalanx = { { 'spell', 'Phalanx II' }, { 'spell', 'Phalanx' }, { 'spell', 'Barrier Tusk' } },
    refresh = { { 'spell', 'Battery Charge' }, { 'spell', 'Refresh III' }, { 'spell', 'Refresh II' }, { 'spell', 'Refresh' } },
}

-- ---------------------------------------------------------------------------
-- Utility helpers
-- ---------------------------------------------------------------------------
local function trim(s)
    if type(s) ~= 'string' then return '' end
    return (s:gsub('^%s+', ''):gsub('%s+$', ''))
end

local function lower(s)
    if type(s) ~= 'string' then return '' end
    return s:lower()
end

local function lua_escape(s)
    if type(s) ~= 'string' then return '' end
    return s:gsub('\\', '\\\\'):gsub('"', '\\"'):gsub('\n', ' '):gsub('\r', '')
end

local function split_pipe(s)
    local out = {}
    if not s then return out end
    local start = 1
    while true do
        local pos = s:find('|', start, true)
        if not pos then
            out[#out + 1] = s:sub(start)
            break
        end
        out[#out + 1] = s:sub(start, pos - 1)
        start = pos + 1
    end
    return out
end

local function make_short_label(name)
    if not name or name == '' then return '' end
    if #name <= 12 then return name end
    return name:sub(1, 11) .. '.'
end

local function default_action()
    return {
        label           = '',
        command         = '',
        kind            = 'cmd',
        action_name     = '',
        resolver        = 'none',      -- 'none' | 'smart_heal' | 'smart_dispel' | 'smart_stun' | 'mark_target'
        resolver_target = 'lowest_party', -- 'lowest_party' | 'marked' | 'target' | 'self'
        threshold       = 90,
        element         = -1,
    }
end

local function default_step()
    local s = default_action()
    s.advance_on    = 'action_success' -- 'action_success' | 'on_press' | 'buff_gained' | 'recast_down'
    s.advance_param = ''
    return s
end

local function default_reset()
    return {
        timeout_sec      = 12,
        on_recast_ready  = '',
        on_buff_lost     = '',
        on_target_change = false,
        on_complete      = true,
    }
end

local function default_rule()
    local r = default_action()
    r.condition     = 'always'
    r.cond_param    = ''
    r.require_ready = true
    return r
end

local function default_slot()
    return {
        mode   = 'static', -- 'static' | 'sequence' | 'adaptive'
        static = default_action(),
        steps  = {},
        reset  = default_reset(),
        rules  = {},
    }
end

local function default_config()
    local sets = {}
    for s = 1, M.NUM_SETS do
        sets[s] = {}
        for k = 1, M.NUM_SLOTS do
            sets[s][k] = default_slot()
        end
    end
    return {
        active_set         = 1,
        hold_mode          = false,
        auto_close_on_fire = false,
        set_names          = { 'Set 1', 'Set 2', 'Set 3', 'Set 4' },
        sets               = sets,
    }
end

local function ensure_seq_state(set_idx, slot_idx)
    if not Combat.seq_state[set_idx] then Combat.seq_state[set_idx] = {} end
    local st = Combat.seq_state[set_idx][slot_idx]
    if not st then
        st = { step = 1, last_t = 0, last_tid = 0 }
        Combat.seq_state[set_idx][slot_idx] = st
    end
    return st
end

local function reset_seq(set_idx, slot_idx)
    local st = ensure_seq_state(set_idx, slot_idx)
    st.step = 1
    st.last_t = 0
    st.last_tid = 0
    dirty = true
end

-- ---------------------------------------------------------------------------
-- Persistence (data/quickbar.lua)
-- ---------------------------------------------------------------------------
local function serialize_action(a, indent)
    return ('%s{ label = "%s", command = "%s", kind = "%s", action_name = "%s", resolver = "%s", resolver_target = "%s", threshold = %d, element = %d }'):format(
        indent,
        lua_escape(a.label or ''),
        lua_escape(a.command or ''),
        lua_escape(a.kind or 'cmd'),
        lua_escape(a.action_name or ''),
        lua_escape(a.resolver or 'none'),
        lua_escape(a.resolver_target or 'lowest_party'),
        tonumber(a.threshold) or 90,
        tonumber(a.element) or -1
    )
end

local function save_config()
    if qb_file == '' or not config then return false end
    local f = io.open(qb_file, 'w')
    if not f then return false end
    f:write('return {\n')
    f:write(('    active_set = %d,\n'):format(config.active_set or 1))
    f:write(('    hold_mode = %s,\n'):format(config.hold_mode and 'true' or 'false'))
    f:write(('    auto_close_on_fire = %s,\n'):format(config.auto_close_on_fire and 'true' or 'false'))
    local sn = {}
    for i = 1, M.NUM_SETS do
        sn[i] = ('"%s"'):format(lua_escape(config.set_names[i] or ('Set ' .. i)))
    end
    f:write(('    set_names = { %s },\n'):format(table.concat(sn, ', ')))
    f:write('    sets = {\n')
    for s = 1, M.NUM_SETS do
        f:write('        {\n')
        for k = 1, M.NUM_SLOTS do
            local sl = config.sets[s][k] or default_slot()
            f:write(('            { -- %s\n'):format(M.SLOT_LABELS[k]))
            f:write(('                mode = "%s",\n'):format(lua_escape(sl.mode or 'static')))
            f:write('                static = ' .. serialize_action(sl.static or default_action(), '') .. ',\n')
            local r = sl.reset or default_reset()
            f:write(('                reset = { timeout_sec = %d, on_recast_ready = "%s", on_buff_lost = "%s", on_target_change = %s, on_complete = %s },\n'):format(
                tonumber(r.timeout_sec) or 12,
                lua_escape(r.on_recast_ready or ''),
                lua_escape(r.on_buff_lost or ''),
                r.on_target_change and 'true' or 'false',
                (r.on_complete ~= false) and 'true' or 'false'
            ))
            f:write('                steps = {\n')
            for i = 1, #(sl.steps or {}) do
                local st = sl.steps[i]
                f:write(('                    { label = "%s", command = "%s", kind = "%s", action_name = "%s", resolver = "%s", resolver_target = "%s", threshold = %d, element = %d, advance_on = "%s", advance_param = "%s" },\n'):format(
                    lua_escape(st.label or ''),
                    lua_escape(st.command or ''),
                    lua_escape(st.kind or 'cmd'),
                    lua_escape(st.action_name or ''),
                    lua_escape(st.resolver or 'none'),
                    lua_escape(st.resolver_target or 'lowest_party'),
                    tonumber(st.threshold) or 90,
                    tonumber(st.element) or -1,
                    lua_escape(st.advance_on or 'action_success'),
                    lua_escape(st.advance_param or '')
                ))
            end
            f:write('                },\n')
            f:write('                rules = {\n')
            for i = 1, #(sl.rules or {}) do
                local ru = sl.rules[i]
                f:write(('                    { condition = "%s", cond_param = "%s", require_ready = %s, label = "%s", command = "%s", kind = "%s", action_name = "%s", resolver = "%s", resolver_target = "%s", threshold = %d, element = %d },\n'):format(
                    lua_escape(ru.condition or 'always'),
                    lua_escape(ru.cond_param or ''),
                    (ru.require_ready ~= false) and 'true' or 'false',
                    lua_escape(ru.label or ''),
                    lua_escape(ru.command or ''),
                    lua_escape(ru.kind or 'cmd'),
                    lua_escape(ru.action_name or ''),
                    lua_escape(ru.resolver or 'none'),
                    lua_escape(ru.resolver_target or 'lowest_party'),
                    tonumber(ru.threshold) or 90,
                    tonumber(ru.element) or -1
                ))
            end
            f:write('                },\n')
            f:write('            },\n')
        end
        f:write('        },\n')
    end
    f:write('    },\n}\n')
    f:close()
    return true
end

local function normalize_action(src, dst)
    if type(src) ~= 'table' then return dst end
    dst.label           = type(src.label) == 'string' and src.label or dst.label
    dst.command         = type(src.command) == 'string' and src.command or dst.command
    dst.kind            = type(src.kind) == 'string' and src.kind or dst.kind
    dst.action_name     = type(src.action_name) == 'string' and src.action_name or dst.action_name
    dst.resolver        = type(src.resolver) == 'string' and src.resolver or dst.resolver
    dst.resolver_target = type(src.resolver_target) == 'string' and src.resolver_target or dst.resolver_target
    dst.threshold       = tonumber(src.threshold) or dst.threshold
    dst.element         = tonumber(src.element) or dst.element
    return dst
end

local function normalize_slot(src)
    local sl = default_slot()
    if type(src) ~= 'table' then return sl end
    if src.mode == 'sequence' or src.mode == 'adaptive' or src.mode == 'static' then
        sl.mode = src.mode
    end
    normalize_action(src.static, sl.static)
    if type(src.reset) == 'table' then
        sl.reset.timeout_sec      = tonumber(src.reset.timeout_sec) or 12
        sl.reset.on_recast_ready  = type(src.reset.on_recast_ready) == 'string' and src.reset.on_recast_ready or ''
        sl.reset.on_buff_lost     = type(src.reset.on_buff_lost) == 'string' and src.reset.on_buff_lost or ''
        sl.reset.on_target_change = src.reset.on_target_change == true
        sl.reset.on_complete      = src.reset.on_complete ~= false
    end
    if type(src.steps) == 'table' then
        for i = 1, math.min(M.MAX_STEPS, #src.steps) do
            local st = default_step()
            normalize_action(src.steps[i], st)
            st.advance_on    = type(src.steps[i].advance_on) == 'string' and src.steps[i].advance_on or 'action_success'
            st.advance_param = type(src.steps[i].advance_param) == 'string' and src.steps[i].advance_param or ''
            sl.steps[i] = st
        end
    end
    if type(src.rules) == 'table' then
        for i = 1, math.min(M.MAX_RULES, #src.rules) do
            local ru = default_rule()
            normalize_action(src.rules[i], ru)
            ru.condition     = type(src.rules[i].condition) == 'string' and src.rules[i].condition or 'always'
            ru.cond_param    = type(src.rules[i].cond_param) == 'string' and src.rules[i].cond_param or ''
            ru.require_ready = src.rules[i].require_ready ~= false
            sl.rules[i] = ru
        end
    end
    return sl
end

local function load_config()
    config = default_config()
    if qb_file == '' then return end
    local f = io.open(qb_file, 'r')
    if not f then
        -- First-time friendly starter defaults on Set 1 so RB immediately shines!
        M.apply_template(1, 5, 'blu_chain', true)
        M.apply_template(1, 6, 'reactive_counter', true)
        M.apply_template(1, 7, 'smart_healer', true)
        M.apply_template(1, 8, 'mark_and_heal', true)
        save_config()
        return
    end
    f:close()
    local ok, loaded = pcall(dofile, qb_file)
    if not ok or type(loaded) ~= 'table' then return end
    config.active_set         = math.max(1, math.min(M.NUM_SETS, tonumber(loaded.active_set) or 1))
    config.hold_mode          = loaded.hold_mode == true
    config.auto_close_on_fire = loaded.auto_close_on_fire == true
    if type(loaded.set_names) == 'table' then
        for i = 1, M.NUM_SETS do
            if type(loaded.set_names[i]) == 'string' and loaded.set_names[i] ~= '' then
                config.set_names[i] = loaded.set_names[i]
            end
        end
    end
    if type(loaded.sets) == 'table' then
        for s = 1, M.NUM_SETS do
            if type(loaded.sets[s]) == 'table' then
                for k = 1, M.NUM_SLOTS do
                    config.sets[s][k] = normalize_slot(loaded.sets[s][k])
                end
            end
        end
    end
end

-- ---------------------------------------------------------------------------
-- Resource indexing (recast IDs, elements, buff names)
-- ---------------------------------------------------------------------------
local function build_res_indices()
    SPELL_BY_NAME = {}
    JA_BY_NAME = {}
    WS_BY_NAME = {}
    SPELL_RECAST_ID_BY_NAME = {}
    JA_RECAST_ID_BY_NAME = {}
    BUFF_ID_BY_NAME = {}

    local res = deps.res
    if not res then return end
    if res.spells then
        for id, sp in pairs(res.spells) do
            if sp and sp.en and sp.en ~= '' then
                local k = lower(sp.en)
                SPELL_BY_NAME[k] = sp
                SPELL_RECAST_ID_BY_NAME[k] = sp.recast_id or id
            end
        end
    end
    if res.job_abilities then
        for id, ja in pairs(res.job_abilities) do
            if ja and ja.en and ja.en ~= '' then
                local k = lower(ja.en)
                JA_BY_NAME[k] = ja
                if ja.recast_id then JA_RECAST_ID_BY_NAME[k] = ja.recast_id end
            end
        end
    end
    if res.weapon_skills then
        for id, ws in pairs(res.weapon_skills) do
            if ws and ws.en and ws.en ~= '' then
                WS_BY_NAME[lower(ws.en)] = ws
            end
        end
    end
    if res.buffs then
        for id, b in pairs(res.buffs) do
            if b and b.en and b.en ~= '' then
                BUFF_ID_BY_NAME[lower(b.en)] = id
            end
        end
    end
end

-- ---------------------------------------------------------------------------
-- Context builder & live capability checks
-- ---------------------------------------------------------------------------
local function build_context()
    local now = os.clock()
    local player = windower.ffxi.get_player()
    if not player then return nil end

    local ctx = {
        now       = now,
        player    = player,
        mjob      = player.main_job_id or 0,
        mlvl      = player.main_job_level or 0,
        sjob      = player.sub_job_id or 0,
        slvl      = player.sub_job_level or 0,
        mp        = (player.vitals and player.vitals.mp) or 0,
        tp        = (player.vitals and player.vitals.tp) or 0,
        hpp       = (player.vitals and player.vitals.hpp) or 100,
        in_combat = (player.status == 1),
        jp_spent  = 0,
        known_sp  = windower.ffxi.get_spells and windower.ffxi.get_spells() or {},
        blu_set   = {},
        has_blu   = false,
        known_ja  = {},
        known_ws  = {},
        sp_recast = windower.ffxi.get_spell_recasts and windower.ffxi.get_spell_recasts() or {},
        ja_recast = windower.ffxi.get_ability_recasts and windower.ffxi.get_ability_recasts() or {},
        buff_names = {},
        party     = {},
        lowest_pm = nil,
        target_id = 0,
        target_mob = nil,
        target_kind = 'none',
        marked_id = Marks.id,
        marked_pm = nil,
        marked_mob = nil,
    }

    local res = deps.res
    local mj = res and res.jobs and res.jobs[ctx.mjob]
    if mj and mj.ens and player.job_points then
        local jpt = player.job_points[mj.ens:lower()]
        if jpt and type(jpt.jp_spent) == 'number' then ctx.jp_spent = jpt.jp_spent end
    end

    if ctx.mjob == 16 and windower.ffxi.get_mjob_data then
        local md = windower.ffxi.get_mjob_data()
        if md and type(md.spells) == 'table' then
            for _, sid in pairs(md.spells) do
                if sid and sid > 0 then ctx.blu_set[sid] = true; ctx.has_blu = true end
            end
        end
    end
    if ctx.sjob == 16 and windower.ffxi.get_sjob_data then
        local sd = windower.ffxi.get_sjob_data()
        if sd and type(sd.spells) == 'table' then
            for _, sid in pairs(sd.spells) do
                if sid and sid > 0 then ctx.blu_set[sid] = true; ctx.has_blu = true end
            end
        end
    end

    local abils = windower.ffxi.get_abilities and windower.ffxi.get_abilities() or {}
    if abils.job_abilities then
        for _, id in ipairs(abils.job_abilities) do
            local ja = res and res.job_abilities and res.job_abilities[id]
            if ja and ja.en then ctx.known_ja[lower(ja.en)] = ja end
        end
    end
    if abils.weapon_skills then
        for _, id in ipairs(abils.weapon_skills) do
            local ws = res and res.weapon_skills and res.weapon_skills[id]
            if ws and ws.en then ctx.known_ws[lower(ws.en)] = ws end
        end
    end

    if type(player.buffs) == 'table' and res and res.buffs then
        for _, bid in ipairs(player.buffs) do
            local b = res.buffs[bid]
            if b and b.en then ctx.buff_names[lower(b.en)] = true end
        end
    end

    -- Party snapshot (p0..p5)
    local party_raw = windower.ffxi.get_party and windower.ffxi.get_party() or {}
    local party_ids = {}
    for i = 0, 5 do
        local pm = party_raw['p' .. i]
        if pm and pm.name and pm.name ~= '' then
            local mob = pm.mob
            local id = (mob and mob.id) or (i == 0 and player.id) or 0
            local in_zone = (mob ~= nil) or (i == 0)
            local dist_sq = (mob and mob.distance) or 0
            local hpp = pm.hpp or 100
            local hp = pm.hp or 0
            local entry = {
                id = id,
                name = pm.name,
                hp = hp,
                hpp = hpp,
                in_zone = in_zone,
                in_range = in_zone and (i == 0 or dist_sq <= 21.5 * 21.5),
                mob = mob,
            }
            ctx.party[#ctx.party + 1] = entry
            if id ~= 0 then party_ids[id] = true end
            if entry.in_range and hpp > 0 then
                if not ctx.lowest_pm or hpp < ctx.lowest_pm.hpp then
                    ctx.lowest_pm = entry
                end
            end
            if Marks.id ~= 0 and id == Marks.id then
                ctx.marked_pm = entry
            end
        end
    end

    -- Resolve marked mob even if outside main party (e.g. alliance / NPC)
    if Marks.id ~= 0 then
        local mm = windower.ffxi.get_mob_by_id(Marks.id)
        if mm and mm.valid_target then
            ctx.marked_mob = mm
            if not ctx.marked_pm then
                ctx.marked_pm = {
                    id = mm.id, name = mm.name or Marks.name, hp = 0,
                    hpp = mm.hpp or 100, in_zone = true,
                    in_range = (mm.distance or 0) <= 21.5 * 21.5, mob = mm,
                }
            end
        else
            -- Keep mark name only if still in party; otherwise leave marked_mob nil
            ctx.marked_mob = nil
        end
    end

    -- Resolve active target (QuetzUI effective target preferred, fallback native 't')
    local tid = (deps.get_target_id and deps.get_target_id()) or 0
    local tmob = (tid ~= 0) and windower.ffxi.get_mob_by_id(tid) or nil
    if not tmob then
        tmob = windower.ffxi.get_mob_by_target and windower.ffxi.get_mob_by_target('t') or nil
        if tmob then tid = tmob.id or 0 end
    end
    ctx.target_id = tid
    ctx.target_mob = tmob
    if tmob then
        if tmob.id == player.id then ctx.target_kind = 'self'
        elseif party_ids[tmob.id] then ctx.target_kind = 'party'
        elseif tmob.is_npc and tmob.spawn_type == 16 then ctx.target_kind = 'enemy'
        elseif tmob.is_npc then ctx.target_kind = 'npc'
        else ctx.target_kind = 'player' end
    end

    return ctx
end

local function can_use_spell(ctx, name)
    local sp = SPELL_BY_NAME[lower(name)]
    if not sp then return false, nil, 999 end
    if not ctx.known_sp[sp.id] then return false, sp, 999 end
    local lvl_m = sp.levels and sp.levels[ctx.mjob]
    local lvl_s = sp.levels and sp.levels[ctx.sjob]
    local ok_m = lvl_m and (lvl_m <= ctx.mlvl or (lvl_m >= 100 and ctx.jp_spent >= lvl_m))
    local ok_s = lvl_s and (lvl_s <= ctx.slvl)
    if not ok_m and not ok_s then return false, sp, 999 end
    if sp.type == 'BlueMagic' and ctx.has_blu and not ctx.blu_set[sp.id] then
        return false, sp, 999
    end
    local rid = sp.recast_id or sp.id
    local ticks = ctx.sp_recast[rid] or 0
    local rec = (type(ticks) == 'number') and (ticks / 60.0) or 0
    return true, sp, rec
end

local function get_action_status(ctx, kind, name)
    if not name or name == '' then return true, 0, -1 end
    local k = lower(name)
    if kind == 'spell' or kind == 'trust' then
        local sp = SPELL_BY_NAME[k]
        if not sp then return true, 0, -1 end
        local rid = sp.recast_id or sp.id
        local ticks = ctx.sp_recast[rid] or 0
        local rec = (type(ticks) == 'number') and (ticks / 60.0) or 0
        local elem = (type(sp.element) == 'number' and sp.element >= 0 and sp.element <= 7) and sp.element or -1
        return rec <= 0.1, rec, elem
    elseif kind == 'ja' then
        local ja = JA_BY_NAME[k]
        local rid = JA_RECAST_ID_BY_NAME[k]
        local rec = (rid and tonumber(ctx.ja_recast[rid])) or 0
        local elem = (ja and type(ja.element) == 'number' and ja.element >= 0 and ja.element <= 7) and ja.element or -1
        return rec <= 0.1, rec, elem
    elseif kind == 'ws' then
        local ws = WS_BY_NAME[k]
        local elem = (ws and type(ws.element) == 'number' and ws.element >= 0 and ws.element <= 7) and ws.element or -1
        return ctx.tp >= 1000, 0, elem
    end
    return true, 0, -1
end

local function is_recast_ready_by_name(ctx, name)
    if not name or name == '' then return false end
    local k = lower(name)
    if SPELL_RECAST_ID_BY_NAME[k] then
        local ticks = ctx.sp_recast[SPELL_RECAST_ID_BY_NAME[k]] or 0
        return ((type(ticks) == 'number') and (ticks / 60.0) or 0) <= 0.1
    end
    if JA_RECAST_ID_BY_NAME[k] then
        local rec = tonumber(ctx.ja_recast[JA_RECAST_ID_BY_NAME[k]]) or 0
        return rec <= 0.1
    end
    return false
end

local function prune_combat(now)
    for id, info in pairs(Combat.enemy_readying_tp) do
        if now > info.expires then Combat.enemy_readying_tp[id] = nil end
    end
    for id, info in pairs(Combat.enemy_casting) do
        if now > info.expires then Combat.enemy_casting[id] = nil end
    end
    for id, info in pairs(Combat.enemy_buffed) do
        if now > info.expires then Combat.enemy_buffed[id] = nil end
    end
end

local function get_active_enemy_flag(tbl, ctx)
    local now = ctx.now
    if ctx.target_kind == 'enemy' and ctx.target_id ~= 0 then
        local f = tbl[ctx.target_id]
        if f and now <= f.expires then return ctx.target_id, f end
    end
    -- Fallback: check any nearby active enemy flag
    for id, f in pairs(tbl) do
        if now <= f.expires then return id, f end
    end
    return 0, nil
end

-- ---------------------------------------------------------------------------
-- Reusable Condition Evaluator
-- ---------------------------------------------------------------------------
local COND_EVAL = {
    always = function() return true end,

    enemy_readying_tp = function(ctx, param)
        local _, f = get_active_enemy_flag(Combat.enemy_readying_tp, ctx)
        if not f then return false end
        if param ~= '' then return lower(f.action):find(lower(param), 1, true) ~= nil end
        return true
    end,

    enemy_casting = function(ctx, param)
        local _, f = get_active_enemy_flag(Combat.enemy_casting, ctx)
        if not f then return false end
        if param ~= '' then return lower(f.action):find(lower(param), 1, true) ~= nil end
        return true
    end,

    enemy_has_buff = function(ctx, param)
        local _, f = get_active_enemy_flag(Combat.enemy_buffed, ctx)
        if not f then return false end
        if param ~= '' then return lower(f.buff):find(lower(param), 1, true) ~= nil end
        return true
    end,

    party_hp_below = function(ctx, param)
        local thresh = tonumber(param) or 90
        return ctx.lowest_pm ~= nil and ctx.lowest_pm.hpp <= thresh
    end,

    marked_not_set = function(ctx)
        return Marks.id == 0
    end,

    marked_is_set = function(ctx)
        return Marks.id ~= 0 and ctx.marked_pm ~= nil
    end,

    marked_hp_below = function(ctx, param)
        local thresh = tonumber(param) or 90
        return ctx.marked_pm ~= nil and ctx.marked_pm.in_range and ctx.marked_pm.hpp > 0 and ctx.marked_pm.hpp <= thresh
    end,

    has_buff = function(ctx, param)
        if param == '' then return false end
        return ctx.buff_names[lower(param)] == true
    end,

    missing_buff = function(ctx, param)
        if param == '' then return false end
        return ctx.buff_names[lower(param)] ~= true
    end,

    recast_ready = function(ctx, param)
        return is_recast_ready_by_name(ctx, param)
    end,

    recast_down = function(ctx, param)
        if param == '' then return false end
        return not is_recast_ready_by_name(ctx, param)
    end,

    tp_at_least = function(ctx, param)
        return ctx.tp >= (tonumber(param) or 1000)
    end,

    mp_at_least = function(ctx, param)
        return ctx.mp >= (tonumber(param) or 100)
    end,

    in_combat = function(ctx)
        return ctx.in_combat
    end,

    target_is_enemy = function(ctx)
        return ctx.target_kind == 'enemy'
    end,

    target_is_party = function(ctx)
        return ctx.target_kind == 'party' or ctx.target_kind == 'self'
    end,
}

-- ---------------------------------------------------------------------------
-- Reusable Smart Action Resolvers
-- ---------------------------------------------------------------------------
local function estimate_missing_hp(pm)
    if not pm then return 0 end
    if pm.hpp >= 100 then return 0 end
    if pm.hp and pm.hp > 0 and pm.hpp > 0 then
        local est_max = pm.hp / (pm.hpp / 100.0)
        return math.max(50, est_max - pm.hp)
    end
    -- Trust/unreported exact HP fallback: rough 2000 HP pool scale
    return (100 - pm.hpp) * 20
end

local function pick_heal_target(ctx, mode)
    if mode == 'marked' then
        return ctx.marked_pm
    elseif mode == 'self' then
        return ctx.party[1]
    elseif mode == 'target' then
        if ctx.target_mob and (ctx.target_kind == 'party' or ctx.target_kind == 'self') then
            for _, pm in ipairs(ctx.party) do
                if pm.id == ctx.target_id then return pm end
            end
            return { id = ctx.target_id, name = ctx.target_mob.name, hp = 0, hpp = ctx.target_mob.hpp or 100, in_range = true }
        end
        return ctx.party[1]
    end
    return ctx.lowest_pm or ctx.party[1]
end

local function resolve_smart_heal(ctx, action)
    local pm = pick_heal_target(ctx, action.resolver_target or 'lowest_party')
    if not pm or pm.id == 0 then
        return {
            label = 'Smart Heal', sublabel = 'No target', command = '',
            ready = false, recast = 0, element = 6, badge = 'HEAL',
        }
    end
    local missing = estimate_missing_hp(pm)
    local best, biggest = nil, nil
    for _, h in ipairs(HEAL_CATALOG) do
        local usable, sp, rec = false, nil, 0
        if h.kind == 'spell' then
            usable, sp, rec = can_use_spell(ctx, h.name)
            if usable and rec <= 0.1 and ctx.mp >= h.cost then
                biggest = h
                if missing > 0 and h.power >= missing then
                    if not best or h.cost < best.cost then best = h end
                end
            end
        elseif h.kind == 'ja' and ctx.known_ja[lower(h.name)] then
            local rid = JA_RECAST_ID_BY_NAME[lower(h.name)]
            rec = (rid and tonumber(ctx.ja_recast[rid])) or 0
            if rec <= 0.1 and ctx.tp >= h.cost then
                biggest = h
                if missing > 0 and h.power >= missing then
                    if not best then best = h end
                end
            end
        end
    end
    local chosen = best or biggest
    if not chosen then
        return {
            label = 'Smart Heal', sublabel = ('%s %d%% (no MP/CD)'):format(pm.name, pm.hpp),
            command = '', ready = false, recast = 0, element = 6, badge = 'HEAL',
        }
    end
    local prefix = (chosen.kind == 'ja') and '/ja' or '/magic'
    local tgt_tok = (pm.id == ctx.player.id) and '<me>' or tostring(pm.id)
    return {
        label    = make_short_label(chosen.name),
        sublabel = ('%s %d%%'):format(pm.name:sub(1, 10), pm.hpp),
        command  = ('input %s "%s" %s'):format(prefix, chosen.name, tgt_tok),
        ready    = true,
        recast   = 0,
        element  = chosen.element or 6,
        badge    = 'HEAL',
    }
end

local function resolve_from_list(ctx, list, fallback_label, badge, enemy_flag_tbl)
    local flag_id = get_active_enemy_flag(enemy_flag_tbl, ctx)
    local tgt_tok = (flag_id ~= 0) and tostring(flag_id) or (ctx.target_id ~= 0 and tostring(ctx.target_id) or '<t>')
    local first_known, first_rec = nil, 0
    for _, entry in ipairs(list) do
        if entry.kind == 'spell' then
            local ok, sp, rec = can_use_spell(ctx, entry.name)
            if ok then
                if not first_known then first_known = entry; first_rec = rec end
                if rec <= 0.1 and ctx.mp >= (entry.cost or 0) then
                    return {
                        label    = make_short_label(entry.name),
                        sublabel = badge,
                        command  = ('input /magic "%s" %s'):format(entry.name, tgt_tok),
                        ready    = true,
                        recast   = 0,
                        element  = entry.element or -1,
                        badge    = badge,
                    }
                end
            end
        elseif entry.kind == 'ja' and ctx.known_ja[lower(entry.name)] then
            local rid = JA_RECAST_ID_BY_NAME[lower(entry.name)]
            local rec = (rid and tonumber(ctx.ja_recast[rid])) or 0
            if not first_known then first_known = entry; first_rec = rec end
            if rec <= 0.1 then
                return {
                    label    = make_short_label(entry.name),
                    sublabel = badge,
                    command  = ('input /ja "%s" %s'):format(entry.name, tgt_tok),
                    ready    = true,
                    recast   = 0,
                    element  = entry.element or -1,
                    badge    = badge,
                }
            end
        elseif entry.kind == 'ws' and ctx.known_ws[lower(entry.name)] then
            if not first_known then first_known = entry; first_rec = 0 end
            if ctx.tp >= (entry.cost or 1000) then
                return {
                    label    = make_short_label(entry.name),
                    sublabel = badge,
                    command  = ('input /ws "%s" %s'):format(entry.name, tgt_tok),
                    ready    = true,
                    recast   = 0,
                    element  = entry.element or -1,
                    badge    = badge,
                }
            end
        end
    end
    return {
        label    = first_known and make_short_label(first_known.name) or fallback_label,
        sublabel = first_known and (first_rec > 0 and ('CD %.0fs'):format(first_rec) or 'No MP/TP') or 'Unavailable',
        command  = '',
        ready    = false,
        recast   = first_rec,
        element  = first_known and first_known.element or -1,
        badge    = badge,
    }
end

local function substitute_tokens(ctx, cmd)
    if not cmd or cmd == '' then return '' end
    local tgt_s = (ctx.target_id ~= 0) and tostring(ctx.target_id) or '<t>'
    local mk_s  = (Marks.id ~= 0) and tostring(Marks.id) or '<me>'
    local lo_s  = (ctx.lowest_pm and ctx.lowest_pm.id ~= 0) and tostring(ctx.lowest_pm.id) or '<me>'
    cmd = cmd:gsub('{t}', tgt_s)
    cmd = cmd:gsub('{marked}', mk_s)
    cmd = cmd:gsub('{lowest}', lo_s)
    return cmd
end

local function resolve_action(ctx, action, badge_override)
    if not action then
        return { label = '-', sublabel = '', command = '', ready = false, recast = 0, element = -1, badge = '' }
    end
    local r = action.resolver or 'none'
    if r == 'smart_heal' then
        return resolve_smart_heal(ctx, action)
    elseif r == 'smart_dispel' then
        return resolve_from_list(ctx, DISPEL_CATALOG, 'Dispel', 'DISPEL', Combat.enemy_buffed)
    elseif r == 'smart_stun' then
        return resolve_from_list(ctx, STUN_CATALOG, 'Stun', 'STUN', Combat.enemy_readying_tp)
    elseif r == 'mark_target' then
        local has_t = ctx.target_id ~= 0 and ctx.target_mob ~= nil
        return {
            label    = 'Mark Target',
            sublabel = has_t and (ctx.target_mob.name or 'Target') or 'No target',
            command  = 'quetz marktarget',
            ready    = has_t,
            recast   = 0,
            element  = 6,
            badge    = 'MARK',
        }
    end

    local ready, rec, elem = get_action_status(ctx, action.kind, action.action_name)
    if action.element and action.element >= 0 then elem = action.element end
    local cmd = substitute_tokens(ctx, action.command)
    local lbl = action.label ~= '' and action.label or (action.action_name ~= '' and make_short_label(action.action_name) or '-')
    local sub = ''
    if rec > 0.1 then
        sub = (rec >= 60) and ('%dm%02ds'):format(math.floor(rec / 60), math.floor(rec % 60)) or ('%.1fs'):format(rec)
    elseif action.kind == 'ws' and ctx.tp < 1000 then
        sub = ('%d TP'):format(ctx.tp)
    end
    return {
        label    = lbl,
        sublabel = sub,
        command  = cmd,
        ready    = ready and cmd ~= '',
        recast   = rec,
        element  = elem,
        badge    = badge_override or '',
    }
end

local function resolve_slot(ctx, set_idx, slot_idx)
    local sl = config.sets[set_idx][slot_idx]
    if not sl then
        return { label = '-', sublabel = '', command = '', ready = false, recast = 0, element = -1, badge = '', active_step = 1, active_rule = 0, reactive = false }
    end

    if sl.mode == 'sequence' then
        local n = #sl.steps
        if n == 0 then
            return { label = '(no steps)', sublabel = 'SEQ', command = '', ready = false, recast = 0, element = -1, badge = 'SEQ', active_step = 1, active_rule = 0, reactive = false }
        end
        local st = ensure_seq_state(set_idx, slot_idx)
        -- Check reset conditions
        if st.step > 1 then
            local r = sl.reset or default_reset()
            local timeout = tonumber(r.timeout_sec) or 0
            if timeout > 0 and st.last_t > 0 and (ctx.now - st.last_t) > timeout then
                reset_seq(set_idx, slot_idx)
            elseif r.on_recast_ready ~= '' and is_recast_ready_by_name(ctx, r.on_recast_ready) and (ctx.now - st.last_t) > 1.2 then
                reset_seq(set_idx, slot_idx)
            elseif r.on_buff_lost ~= '' and not ctx.buff_names[lower(r.on_buff_lost)] and (ctx.now - st.last_t) > 1.2 then
                reset_seq(set_idx, slot_idx)
            elseif r.on_target_change and st.last_tid ~= 0 and ctx.target_id ~= st.last_tid then
                reset_seq(set_idx, slot_idx)
            end
        end
        if st.step < 1 or st.step > n then st.step = 1 end
        local cur_step = sl.steps[st.step]
        -- Auto-advance if waiting on recast_down and cooldown is already running
        if cur_step.advance_on == 'recast_down' and cur_step.action_name ~= '' and not is_recast_ready_by_name(ctx, cur_step.action_name) then
            if st.step < n then
                st.step = st.step + 1
                st.last_t = ctx.now
                cur_step = sl.steps[st.step]
            end
        end
        local res = resolve_action(ctx, cur_step, ('%d/%d'):format(st.step, n))
        res.active_step = st.step
        res.active_rule = 0
        res.reactive    = (st.step > 1)
        return res
    elseif sl.mode == 'adaptive' then
        for i = 1, #sl.rules do
            local ru = sl.rules[i]
            local fn = COND_EVAL[ru.condition or 'always']
            if fn and fn(ctx, ru.cond_param or '') then
                local res = resolve_action(ctx, ru, '')
                if not ru.require_ready or res.ready or ru.resolver == 'mark_target' then
                    res.active_step = 1
                    res.active_rule = i
                    res.reactive    = (ru.condition ~= 'always' and ru.condition ~= '')
                    if res.badge == '' then res.badge = 'ADAPT' end
                    return res
                end
            end
        end
        return { label = '(idle)', sublabel = 'ADAPT', command = '', ready = false, recast = 0, element = -1, badge = 'ADAPT', active_step = 1, active_rule = 0, reactive = false }
    end

    local res = resolve_action(ctx, sl.static, '')
    res.active_step = 1
    res.active_rule = 0
    res.reactive    = false
    return res
end

-- ---------------------------------------------------------------------------
-- Starter Templates
-- ---------------------------------------------------------------------------
local function pick_best_learned(candidates, ctx)
    for _, c in ipairs(candidates) do
        local kind, name = c[1], c[2]
        if kind == 'spell' then
            local ok, sp = can_use_spell(ctx, name)
            if ok and sp then return kind, sp.en, ('input /magic "%s" <me>'):format(sp.en), sp.element or -1 end
        elseif kind == 'ja' and ctx.known_ja[lower(name)] then
            return kind, name, ('input /ja "%s" <me>'):format(name), -1
        end
    end
    return nil
end

function M.apply_template(set_idx, slot_idx, tpl_name, silent)
    set_idx = tonumber(set_idx) or config.active_set
    slot_idx = tonumber(slot_idx) or 1
    if set_idx < 1 or set_idx > M.NUM_SETS or slot_idx < 1 or slot_idx > M.NUM_SLOTS then return end
    local sl = default_slot()
    local ctx = build_context()

    if tpl_name == 'blu_chain' then
        sl.mode = 'sequence'
        sl.reset = {
            timeout_sec = 12,
            on_recast_ready = 'Chain Affinity',
            on_buff_lost = '',
            on_target_change = false,
            on_complete = true,
        }
        sl.steps = {
            {
                label = 'Chain Aff.', command = 'input /ja "Chain Affinity" <me>',
                kind = 'ja', action_name = 'Chain Affinity', resolver = 'none',
                resolver_target = 'self', threshold = 90, element = -1,
                advance_on = 'action_success', advance_param = 'Chain Affinity',
            },
            {
                label = 'Efflux', command = 'input /ja "Efflux" <me>',
                kind = 'ja', action_name = 'Efflux', resolver = 'none',
                resolver_target = 'self', threshold = 90, element = -1,
                advance_on = 'action_success', advance_param = 'Efflux',
            },
            {
                label = 'Savage Blade', command = 'input /ws "Savage Blade" {t}',
                kind = 'ws', action_name = 'Savage Blade', resolver = 'none',
                resolver_target = 'target', threshold = 90, element = 0,
                advance_on = 'action_success', advance_param = 'Savage Blade',
            },
        }
    elseif tpl_name == 'smart_healer' then
        sl.mode = 'adaptive'
        sl.rules = {
            {
                condition = 'party_hp_below', cond_param = '92', require_ready = true,
                label = 'Smart Heal', command = '', kind = 'spell', action_name = '',
                resolver = 'smart_heal', resolver_target = 'lowest_party', threshold = 92, element = 6,
            },
            {
                condition = 'always', cond_param = '', require_ready = false,
                label = 'Heal Self', command = '', kind = 'spell', action_name = '',
                resolver = 'smart_heal', resolver_target = 'self', threshold = 99, element = 6,
            },
        }
    elseif tpl_name == 'mark_and_heal' then
        sl.mode = 'adaptive'
        sl.rules = {
            {
                condition = 'marked_not_set', cond_param = '', require_ready = false,
                label = 'Mark Target', command = 'quetz marktarget', kind = 'cmd', action_name = '',
                resolver = 'mark_target', resolver_target = 'target', threshold = 90, element = 6,
            },
            {
                condition = 'marked_is_set', cond_param = '', require_ready = false,
                label = 'Heal Marked', command = '', kind = 'spell', action_name = '',
                resolver = 'smart_heal', resolver_target = 'marked', threshold = 95, element = 6,
            },
        }
    elseif tpl_name == 'reactive_counter' then
        local ws_name = 'Savage Blade'
        if ctx then
            for _, cand in ipairs(PREFERRED_WS) do
                if ctx.known_ws[lower(cand)] then ws_name = cand; break end
            end
        end
        sl.mode = 'adaptive'
        sl.rules = {
            {
                condition = 'enemy_readying_tp', cond_param = '', require_ready = true,
                label = 'Stun!', command = '', kind = 'spell', action_name = '',
                resolver = 'smart_stun', resolver_target = 'target', threshold = 90, element = 4,
            },
            {
                condition = 'enemy_has_buff', cond_param = '', require_ready = true,
                label = 'Dispel!', command = '', kind = 'spell', action_name = '',
                resolver = 'smart_dispel', resolver_target = 'target', threshold = 90, element = 7,
            },
            {
                condition = 'tp_at_least', cond_param = '1000', require_ready = true,
                label = make_short_label(ws_name), command = ('input /ws "%s" {t}'):format(ws_name),
                kind = 'ws', action_name = ws_name, resolver = 'none',
                resolver_target = 'target', threshold = 90, element = 0,
            },
            {
                condition = 'always', cond_param = '', require_ready = false,
                label = 'Check', command = 'quetz check {t}', kind = 'cmd', action_name = '',
                resolver = 'none', resolver_target = 'target', threshold = 90, element = -1,
            },
        }
    elseif tpl_name == 'buff_cycle' then
        sl.mode = 'adaptive'
        local rules = {}
        local specs = {
            { buff = 'Haste',   line = PREFERRED_BUFF_LINES.haste,   fallback = 'Haste' },
            { buff = 'Phalanx', line = PREFERRED_BUFF_LINES.phalanx, fallback = 'Phalanx' },
            { buff = 'Refresh', line = PREFERRED_BUFF_LINES.refresh, fallback = 'Refresh' },
        }
        for _, spc in ipairs(specs) do
            local kind, name, cmd, elem = nil, spc.fallback, ('input /magic "%s" <me>'):format(spc.fallback), 2
            if ctx then
                local pk, pn, pc, pe = pick_best_learned(spc.line, ctx)
                if pk then kind, name, cmd, elem = pk, pn, pc, pe end
            end
            rules[#rules + 1] = {
                condition = 'missing_buff', cond_param = spc.buff, require_ready = true,
                label = make_short_label(name), command = cmd, kind = kind or 'spell',
                action_name = name, resolver = 'none', resolver_target = 'self',
                threshold = 90, element = elem,
            }
        end
        sl.rules = rules
    end

    config.sets[set_idx][slot_idx] = sl
    reset_seq(set_idx, slot_idx)
    config_ver = config_ver + 1
    dirty = true
    if not silent then
        save_config()
        deps.say(('Quick Bar Set %d [%s]: applied template "%s"'):format(set_idx, M.SLOT_LABELS[slot_idx], tpl_name))
    end
end

-- ---------------------------------------------------------------------------
-- Public API: Lifecycle, Marks, Combat Hooks, Execution, Snapshot
-- ---------------------------------------------------------------------------
function M.init(opts)
    deps.addon_path    = opts.addon_path or ''
    deps.res           = opts.res
    deps.say           = opts.say or deps.say
    deps.get_target_id = opts.get_target_id or deps.get_target_id
    qb_file = deps.addon_path .. '\\data\\quickbar.lua'
    build_res_indices()
    load_config()
    config_ver = config_ver + 1
    dirty = true
end

function M.mark_target(mob_id, mob_name)
    Marks.id = tonumber(mob_id) or 0
    Marks.name = mob_name or ''
    dirty = true
end

function M.clear_mark()
    Marks.id = 0
    Marks.name = ''
    dirty = true
end

function M.get_mark()
    return Marks.id, Marks.name
end

function M.on_zone_change()
    Combat.enemy_readying_tp = {}
    Combat.enemy_casting     = {}
    Combat.enemy_buffed      = {}
    Combat.seq_state         = {}
    dirty = true
end

function M.on_buff_change(gain, name)
    if not name or name == '' then return end
    local lname = lower(name)
    local now = os.clock()
    for s = 1, M.NUM_SETS do
        for k = 1, M.NUM_SLOTS do
            local sl = config.sets[s][k]
            if sl and sl.mode == 'sequence' and #sl.steps > 0 then
                local st = ensure_seq_state(s, k)
                local cur = sl.steps[st.step]
                if gain and cur and cur.advance_on == 'buff_gained' then
                    local want = lower(cur.advance_param ~= '' and cur.advance_param or cur.action_name)
                    if want ~= '' and lname == want then
                        if st.step < #sl.steps then
                            st.step = st.step + 1
                            st.last_t = now
                        elseif sl.reset.on_complete then
                            reset_seq(s, k)
                        end
                        dirty = true
                    end
                elseif not gain and st.step > 1 and sl.reset.on_buff_lost ~= '' and lower(sl.reset.on_buff_lost) == lname then
                    reset_seq(s, k)
                end
            end
        end
    end
end

function M.on_action(act)
    if not act or not config or not deps.res then return end
    local player = windower.ffxi.get_player()
    if not player then return end
    local now = os.clock()
    local cat = act.category or 0
    local actor_id = act.actor_id or 0
    local p = act.param or 0
    local t1 = act.targets and act.targets[1]
    local fa = t1 and t1.actions and t1.actions[1]
    local aid = (fa and fa.param) or 0
    local res = deps.res

    -- Player action completion -> advance sequences waiting on 'action_success'
    if actor_id == player.id then
        local resolved_name = nil
        if cat == 3 and res.weapon_skills and res.weapon_skills[p] then
            resolved_name = res.weapon_skills[p].en
        elseif cat == 4 and res.spells and res.spells[p] then
            resolved_name = res.spells[p].en
        elseif cat == 5 and res.items and res.items[p] then
            resolved_name = res.items[p].en
        elseif (cat == 6 or cat == 14 or cat == 15) and res.job_abilities and res.job_abilities[p] then
            resolved_name = res.job_abilities[p].en
        elseif cat == 13 then
            local e = (res.job_abilities and res.job_abilities[p]) or (res.monster_abilities and res.monster_abilities[p])
            resolved_name = e and e.en
        end
        if resolved_name and resolved_name ~= '' then
            local lname = lower(resolved_name)
            for s = 1, M.NUM_SETS do
                for k = 1, M.NUM_SLOTS do
                    local sl = config.sets[s][k]
                    if sl and sl.mode == 'sequence' and #sl.steps > 0 then
                        local st = ensure_seq_state(s, k)
                        local cur = sl.steps[st.step]
                        if cur and cur.advance_on == 'action_success' then
                            local want = lower(cur.advance_param ~= '' and cur.advance_param or cur.action_name)
                            if want ~= '' and lname == want then
                                if st.step < #sl.steps then
                                    st.step = st.step + 1
                                    st.last_t = now
                                    st.last_tid = (deps.get_target_id and deps.get_target_id()) or 0
                                elseif sl.reset.on_complete then
                                    reset_seq(s, k)
                                end
                                dirty = true
                            end
                        end
                    end
                end
            end
        end
        return
    end

    -- Enemy combat reactivity tracking
    local actor_mob = windower.ffxi.get_mob_by_id(actor_id)
    local is_enemy = actor_mob and actor_mob.is_npc == true and actor_mob.spawn_type == 16
    if is_enemy then
        if cat == 7 then -- Enemy TP move start/interrupt
            if p == 24931 then
                local ma = res.monster_abilities and res.monster_abilities[aid]
                Combat.enemy_readying_tp[actor_id] = { action = (ma and ma.en) or 'Special Move', expires = now + 4.5 }
                dirty = true
            elseif p == 28787 then
                Combat.enemy_readying_tp[actor_id] = nil
                dirty = true
            end
        elseif cat == 11 then -- Enemy TP move finish
            Combat.enemy_readying_tp[actor_id] = nil
            local msg_id = fa and fa.message or 0
            local mtxt = (res.action_messages and res.action_messages[msg_id] and res.action_messages[msg_id].en) or ''
            if mtxt:lower():find('gains the effect') or (t1 and t1.id == actor_id and mtxt:lower():find('effect')) then
                local br = res.buffs and res.buffs[aid]
                Combat.enemy_buffed[actor_id] = { buff = (br and br.en) or 'Buff', expires = now + 45.0 }
            end
            dirty = true
        elseif cat == 8 then -- Enemy spell cast start/interrupt
            if p == 24931 then
                local sp = res.spells and res.spells[aid]
                Combat.enemy_casting[actor_id] = { action = (sp and sp.en) or 'Spell', expires = now + 6.0 }
                dirty = true
            elseif p == 28787 then
                Combat.enemy_casting[actor_id] = nil
                dirty = true
            end
        elseif cat == 4 then -- Enemy spell finish
            Combat.enemy_casting[actor_id] = nil
            local msg_id = fa and fa.message or 0
            local mtxt = (res.action_messages and res.action_messages[msg_id] and res.action_messages[msg_id].en) or ''
            if mtxt:lower():find('gains the effect') or (t1 and t1.id == actor_id) then
                local sp = res.spells and res.spells[p]
                local br = res.buffs and res.buffs[aid]
                if sp and (sp.type == 'EnhancingMagic' or (sp.targets and sp.targets.Self)) then
                    Combat.enemy_buffed[actor_id] = { buff = (br and br.en) or sp.en or 'Buff', expires = now + 45.0 }
                elseif mtxt:lower():find('gains the effect') then
                    Combat.enemy_buffed[actor_id] = { buff = (br and br.en) or 'Buff', expires = now + 45.0 }
                end
            end
            dirty = true
        end
    end

    -- Detect dispel / buff removal on any enemy target
    if act.targets and res.action_messages then
        for _, tgt in ipairs(act.targets) do
            if tgt.id and Combat.enemy_buffed[tgt.id] and tgt.actions then
                for _, a in ipairs(tgt.actions) do
                    local msg = res.action_messages[a.message or 0]
                    if msg and msg.en then
                        local ml = msg.en:lower()
                        if ml:find('disappears') or ml:find('loses the effect') or ml:find('no longer') then
                            Combat.enemy_buffed[tgt.id] = nil
                            dirty = true
                        end
                    end
                end
            end
        end
    end
end

function M.fire_slot(slot_idx)
    if not config then return end
    slot_idx = tonumber(slot_idx)
    if not slot_idx or slot_idx < 1 or slot_idx > M.NUM_SLOTS then return end
    local ctx = build_context()
    if not ctx then return end
    local set_idx = config.active_set
    local resolved = resolve_slot(ctx, set_idx, slot_idx)
    if resolved.command and resolved.command ~= '' then
        windower.send_command(resolved.command)
        local sl = config.sets[set_idx][slot_idx]
        if sl and sl.mode == 'sequence' and #sl.steps > 0 then
            local st = ensure_seq_state(set_idx, slot_idx)
            local cur = sl.steps[st.step]
            if cur and cur.advance_on == 'on_press' then
                if st.step < #sl.steps then
                    st.step = st.step + 1
                    st.last_t = ctx.now
                    st.last_tid = ctx.target_id
                elseif sl.reset.on_complete then
                    reset_seq(set_idx, slot_idx)
                end
                dirty = true
            else
                st.last_t = ctx.now
                st.last_tid = ctx.target_id
            end
        end
    end
end

function M.build_snapshot()
    if not config then return nil end
    local ctx = build_context()
    if not ctx then return nil end
    prune_combat(ctx.now)

    local sets_out = {}
    for s = 1, M.NUM_SETS do
        local slots_out = {}
        for k = 1, M.NUM_SLOTS do
            local sl = config.sets[s][k]
            local resolved = resolve_slot(ctx, s, k)
            local st = ensure_seq_state(s, k)
            slots_out[k] = {
                mode        = sl.mode,
                static      = sl.static,
                reset       = sl.reset,
                steps       = sl.steps,
                rules       = sl.rules,
                active_step = st.step,
                active_rule = resolved.active_rule or 0,
                resolved    = resolved,
            }
        end
        sets_out[s] = slots_out
    end

    return {
        version            = config_ver,
        active_set         = config.active_set,
        hold_mode          = config.hold_mode,
        auto_close_on_fire = config.auto_close_on_fire,
        set_names          = config.set_names,
        marked_id          = Marks.id,
        marked_name        = Marks.name,
        sets               = sets_out,
    }
end

-- ---------------------------------------------------------------------------
-- Command handler (quetz qb <op> <pipe-delimited payload>)
-- ---------------------------------------------------------------------------
function M.handle_command(args)
    if not config then return end
    local op = lower(args[1] or '')
    local rest = table.concat(args, ' ', 2)
    local p = split_pipe(rest)

    if op == 'fire' then
        M.fire_slot(tonumber(args[2]))
        return
    elseif op == 'setset' then
        local s = tonumber(args[2])
        if s and s >= 1 and s <= M.NUM_SETS then
            config.active_set = s
            save_config()
            config_ver = config_ver + 1
            dirty = true
        end
    elseif op == 'holdmode' then
        config.hold_mode = (args[2] == '1' or args[2] == 'true' or args[2] == 'on')
        save_config()
        config_ver = config_ver + 1
    elseif op == 'autoclose' then
        config.auto_close_on_fire = (args[2] == '1' or args[2] == 'true' or args[2] == 'on')
        save_config()
        config_ver = config_ver + 1
    elseif op == 'mode' then
        local s, k, m = tonumber(p[1]), tonumber(p[2]), lower(p[3] or '')
        if s and k and config.sets[s] and config.sets[s][k] and (m == 'static' or m == 'sequence' or m == 'adaptive') then
            config.sets[s][k].mode = m
            reset_seq(s, k)
            save_config()
            config_ver = config_ver + 1
        end
    elseif op == 'template' then
        M.apply_template(tonumber(p[1]), tonumber(p[2]), lower(p[3] or ''), false)
    elseif op == 'setstatic' then
        -- set|slot|label|command|kind|action_name|resolver|resolver_target|threshold|element
        local s, k = tonumber(p[1]), tonumber(p[2])
        if s and k and config.sets[s] and config.sets[s][k] then
            local a = config.sets[s][k].static
            a.label           = p[3] or ''
            a.command         = p[4] or ''
            a.kind            = p[5] or 'cmd'
            a.action_name     = p[6] or ''
            a.resolver        = p[7] or 'none'
            a.resolver_target = p[8] or 'lowest_party'
            a.threshold       = tonumber(p[9]) or 90
            a.element         = tonumber(p[10]) or -1
            save_config()
            config_ver = config_ver + 1
        end
    elseif op == 'addstep' then
        local s, k = tonumber(p[1]), tonumber(p[2])
        if s and k and config.sets[s] and config.sets[s][k] then
            local steps = config.sets[s][k].steps
            if #steps < M.MAX_STEPS then
                steps[#steps + 1] = default_step()
                save_config()
                config_ver = config_ver + 1
            end
        end
    elseif op == 'delstep' then
        local s, k, idx = tonumber(p[1]), tonumber(p[2]), tonumber(p[3])
        if s and k and idx and config.sets[s] and config.sets[s][k] and config.sets[s][k].steps[idx] then
            table.remove(config.sets[s][k].steps, idx)
            reset_seq(s, k)
            save_config()
            config_ver = config_ver + 1
        end
    elseif op == 'movestep' then
        local s, k, idx, dir = tonumber(p[1]), tonumber(p[2]), tonumber(p[3]), tonumber(p[4])
        if s and k and idx and dir and config.sets[s] and config.sets[s][k] then
            local steps = config.sets[s][k].steps
            local dst = idx + dir
            if steps[idx] and dst >= 1 and dst <= #steps then
                steps[idx], steps[dst] = steps[dst], steps[idx]
                save_config()
                config_ver = config_ver + 1
            end
        end
    elseif op == 'setstep' then
        -- set|slot|idx|label|command|kind|action_name|resolver|resolver_target|threshold|element|advance_on|advance_param
        local s, k, idx = tonumber(p[1]), tonumber(p[2]), tonumber(p[3])
        if s and k and idx and config.sets[s] and config.sets[s][k] and config.sets[s][k].steps[idx] then
            local st = config.sets[s][k].steps[idx]
            st.label           = p[4] or ''
            st.command         = p[5] or ''
            st.kind            = p[6] or 'cmd'
            st.action_name     = p[7] or ''
            st.resolver        = p[8] or 'none'
            st.resolver_target = p[9] or 'lowest_party'
            st.threshold       = tonumber(p[10]) or 90
            st.element         = tonumber(p[11]) or -1
            st.advance_on      = p[12] or 'action_success'
            st.advance_param   = p[13] or ''
            save_config()
            config_ver = config_ver + 1
        end
    elseif op == 'setreset' then
        -- set|slot|timeout_sec|on_recast_ready|on_buff_lost|on_target_change|on_complete
        local s, k = tonumber(p[1]), tonumber(p[2])
        if s and k and config.sets[s] and config.sets[s][k] then
            local r = config.sets[s][k].reset
            r.timeout_sec      = tonumber(p[3]) or 12
            r.on_recast_ready  = p[4] or ''
            r.on_buff_lost     = p[5] or ''
            r.on_target_change = (p[6] == '1' or p[6] == 'true')
            r.on_complete      = (p[7] ~= '0' and p[7] ~= 'false')
            save_config()
            config_ver = config_ver + 1
        end
    elseif op == 'resetseq' then
        reset_seq(tonumber(p[1]) or config.active_set, tonumber(p[2]) or 1)
    elseif op == 'addrule' then
        local s, k = tonumber(p[1]), tonumber(p[2])
        if s and k and config.sets[s] and config.sets[s][k] then
            local rules = config.sets[s][k].rules
            if #rules < M.MAX_RULES then
                rules[#rules + 1] = default_rule()
                save_config()
                config_ver = config_ver + 1
            end
        end
    elseif op == 'delrule' then
        local s, k, idx = tonumber(p[1]), tonumber(p[2]), tonumber(p[3])
        if s and k and idx and config.sets[s] and config.sets[s][k] and config.sets[s][k].rules[idx] then
            table.remove(config.sets[s][k].rules, idx)
            save_config()
            config_ver = config_ver + 1
        end
    elseif op == 'moverule' then
        local s, k, idx, dir = tonumber(p[1]), tonumber(p[2]), tonumber(p[3]), tonumber(p[4])
        if s and k and idx and dir and config.sets[s] and config.sets[s][k] then
            local rules = config.sets[s][k].rules
            local dst = idx + dir
            if rules[idx] and dst >= 1 and dst <= #rules then
                rules[idx], rules[dst] = rules[dst], rules[idx]
                save_config()
                config_ver = config_ver + 1
            end
        end
    elseif op == 'setrule' then
        -- set|slot|idx|condition|cond_param|require_ready|label|command|kind|action_name|resolver|resolver_target|threshold|element
        local s, k, idx = tonumber(p[1]), tonumber(p[2]), tonumber(p[3])
        if s and k and idx and config.sets[s] and config.sets[s][k] and config.sets[s][k].rules[idx] then
            local ru = config.sets[s][k].rules[idx]
            ru.condition       = p[4] or 'always'
            ru.cond_param      = p[5] or ''
            ru.require_ready   = (p[6] ~= '0' and p[6] ~= 'false')
            ru.label           = p[7] or ''
            ru.command         = p[8] or ''
            ru.kind            = p[9] or 'cmd'
            ru.action_name     = p[10] or ''
            ru.resolver        = p[11] or 'none'
            ru.resolver_target = p[12] or 'lowest_party'
            ru.threshold       = tonumber(p[13]) or 90
            ru.element         = tonumber(p[14]) or -1
            save_config()
            config_ver = config_ver + 1
        end
    elseif op == 'reload' then
        load_config()
        config_ver = config_ver + 1
        dirty = true
        deps.say('Reloaded data/quickbar.lua')
    end
end

return M
