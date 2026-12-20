-- gs_architect.lua
-- GearSwap Set Architect bridge for QuetzUI.
-- Mirrors the exact nested set schema used by blu_engine / bst_engine / pup_engine
-- and supports all jobs with safe atomic writes and automatic .quetz.bak rollback backup.

local M = {}

local SLOTS_ORDER = {
    'main', 'sub', 'range', 'ammo',
    'head', 'neck', 'left_ear', 'right_ear',
    'body', 'hands', 'left_ring', 'right_ring',
    'back', 'waist', 'legs', 'feet',
}

local EQUIP_BAGS = { 0, 8, 10, 11, 12, 13, 14, 15, 16 }

local SLOT_ID_TO_NAME = {
    [0]  = 'main',
    [1]  = 'sub',
    [2]  = 'range',
    [3]  = 'ammo',
    [4]  = 'head',
    [5]  = 'body',
    [6]  = 'hands',
    [7]  = 'legs',
    [8]  = 'feet',
    [9]  = 'neck',
    [10] = 'waist',
    [11] = 'left_ear',
    [12] = 'right_ear',
    [13] = 'left_ring',
    [14] = 'right_ring',
    [15] = 'back',
}

local SLOT_NAME_TO_ID = {}
for id, name in pairs(SLOT_ID_TO_NAME) do
    SLOT_NAME_TO_ID[name] = id
end

local DEFENSE_SETS = { 'High', 'Medium', 'Low', 'Magic Evasion', 'Hybrid' }
local BLU_SPELL_CATS = { 'Default', 'Physical', 'Magical', 'Magic Accuracy', 'Healing', 'Enhancing', 'Breath' }
local SPELL_SCHOOLS = { 'Elemental Magic', 'Enfeebling Magic', 'Enhancing Magic', 'Healing Magic' }
local PET_READY_SETS = { 'Ready (Physical)', 'Ready (Magical)', 'Ready (Magic Acc)', 'Ready (Default)' }

local ABILITY_TYPES = {
    JobAbility = true,
    Ward = true,
    Effusion = true,
    Waltz = true,
    Samba = true,
    Jig = true,
    Step = true,
    Flourish1 = true,
    Flourish2 = true,
    Flourish3 = true,
    Scholar = true,
    Rune = true,
    CorsairRoll = true,
    CorsairShot = true,
    PetCommand = true,
    BloodPactRage = true,
    BloodPactWard = true,
}

local SLOT_SET = {}
for _, s in ipairs(SLOTS_ORDER) do SLOT_SET[s] = true end

local function ensure_dir(path)
    local norm = path:gsub('\\', '/')
    local acc = ''
    local first = true
    for seg in norm:gmatch('[^/]+') do
        if first and seg:match('^%a:$') then
            acc = seg .. '/'
        else
            acc = acc .. seg .. '/'
            if windower.dir_exists and not windower.dir_exists(acc) then
                windower.create_dir(acc)
            end
        end
        first = false
    end
end

local function split_path(id)
    local parts = {}
    if not id or id == '' then return parts end
    for seg in tostring(id):gmatch('[^|]+') do
        parts[#parts + 1] = seg
    end
    return parts
end

local function join_path(parts)
    return table.concat(parts, '|')
end

local function is_identifier(s)
    return type(s) == 'string' and s:match('^[%a_][%w_]*$') ~= nil
end

local function escape_str(s)
    return string.format('%q', tostring(s))
end

local function serialize_value(val, indent)
    local t = type(val)
    if t == 'string' then
        return escape_str(val)
    elseif t == 'number' or t == 'boolean' then
        return tostring(val)
    elseif t ~= 'table' then
        return 'nil'
    end

    if val.name and type(val.name) == 'string' then
        if type(val.augments) == 'table' and #val.augments > 0 then
            local augs = {}
            for _, a in ipairs(val.augments) do
                augs[#augs + 1] = escape_str(a)
            end
            return '{ name = ' .. escape_str(val.name) .. ', augments = { ' .. table.concat(augs, ', ') .. ' } }'
        else
            return escape_str(val.name)
        end
    end

    local next_indent = indent .. '    '
    local lines = {}
    local emitted = {}
    for _, slot in ipairs(SLOTS_ORDER) do
        if val[slot] ~= nil then
            emitted[slot] = true
            lines[#lines + 1] = next_indent .. slot .. ' = ' .. serialize_value(val[slot], next_indent) .. ','
        end
    end

    local keys = {}
    for k in pairs(val) do
        if not emitted[k] then
            keys[#keys + 1] = k
        end
    end
    table.sort(keys, function(a, b) return tostring(a) < tostring(b) end)

    for _, k in ipairs(keys) do
        local v = val[k]
        local k_str
        if type(k) == 'number' then
            k_str = '[' .. tostring(k) .. ']'
        elseif is_identifier(k) then
            k_str = k
        else
            k_str = '[' .. escape_str(k) .. ']'
        end
        lines[#lines + 1] = next_indent .. k_str .. ' = ' .. serialize_value(v, next_indent) .. ','
    end

    if #lines == 0 then
        return '{}'
    end
    return '{\n' .. table.concat(lines, '\n') .. '\n' .. indent .. '}'
end

local function is_gear_entry(v)
    if type(v) == 'string' and v ~= '' then return true end
    if type(v) == 'table' and type(v.name) == 'string' and v.name ~= '' then return true end
    return false
end

local function looks_like_gear_set(tbl)
    if type(tbl) ~= 'table' then return false end
    for k, v in pairs(tbl) do
        if not SLOT_SET[k] or not is_gear_entry(v) then
            return false
        end
    end
    return next(tbl) ~= nil
end

local function count_and_summarize(tbl)
    if type(tbl) ~= 'table' then return 0, '(empty)' end
    local cnt = 0
    local parts = {}
    for _, slot in ipairs(SLOTS_ORDER) do
        local v = tbl[slot]
        if type(v) == 'string' and v ~= '' then
            cnt = cnt + 1
            if #parts < 4 then parts[#parts + 1] = slot .. '=' .. v end
        elseif type(v) == 'table' and type(v.name) == 'string' and v.name ~= '' then
            cnt = cnt + 1
            if #parts < 4 then parts[#parts + 1] = slot .. '=' .. v.name end
        end
    end
    if cnt == 0 then return 0, '(empty)' end
    local suffix = (cnt > #parts) and (', +' .. (cnt - #parts) .. ' more') or ''
    return cnt, table.concat(parts, ', ') .. suffix
end

local function read_table_path(root, keys)
    local cur = root
    for i = 1, #keys do
        if type(cur) ~= 'table' then return nil end
        cur = cur[keys[i]]
    end
    return type(cur) == 'table' and cur or nil
end

local function ensure_table_path(root, keys)
    local cur = root
    for i = 1, #keys do
        local k = keys[i]
        if type(cur[k]) ~= 'table' then
            cur[k] = {}
        end
        cur = cur[k]
    end
    return cur
end

function M.resolve_store(player)
    local pname = (player and player.name and player.name ~= '' and player.name:lower()) or 'default'
    local job = (player and player.main_job and player.main_job ~= '' and player.main_job:upper()) or 'NON'
    local job_l = job:lower()

    local windower_root = (windower.windower_path or 'C:\\windower\\'):gsub('\\', '/'):gsub('/+$', '')
    local gs_saved_dir = windower_root .. '/addons/GearSwap/data/' .. job_l .. '_engine/saved'

    if windower.dir_exists and windower.dir_exists(gs_saved_dir) then
        local path = gs_saved_dir .. '/' .. pname .. '_' .. job_l .. '_sets.lua'
        return {
            path = path,
            is_live_gs = true,
            source_label = job .. ' Engine (Live GS)',
            job = job,
            sub_job = (player and player.sub_job and player.sub_job:upper()) or '',
        }
    end

    local local_dir = (windower.addon_path:gsub('\\', '/'):gsub('/+$', '')) .. '/data/gs_sets'
    ensure_dir(local_dir)
    return {
        path = local_dir .. '/' .. pname .. '_' .. job_l .. '_sets.lua',
        is_live_gs = false,
        source_label = 'QuetzUI Local (' .. job .. ')',
        job = job,
        sub_job = (player and player.sub_job and player.sub_job:upper()) or '',
    }
end

function M.load_store(player)
    local info = M.resolve_store(player)
    local data = { Player = { MainJob = {}, SubJob = {} } }

    local f = io.open(info.path, 'r')
    if f then
        local content = f:read('*a')
        f:close()
        local fn = loadstring(content or '', info.path)
        if fn then
            local ok, loaded = pcall(fn)
            if ok and type(loaded) == 'table' then
                data = loaded
            end
        end
    end

    if type(data.Player) ~= 'table' then data.Player = {} end
    if type(data.Player.MainJob) ~= 'table' then data.Player.MainJob = {} end
    if type(data.Player.SubJob) ~= 'table' then data.Player.SubJob = {} end
    return data, info
end

function M.save_store(data, info)
    if not info or not info.path then return false, 'No store path' end

    -- Rollback safety backup before first write to a live GearSwap file
    if info.is_live_gs then
        local bak_path = info.path .. '.quetz.bak'
        local fb_check = io.open(bak_path, 'r')
        if fb_check then
            fb_check:close()
        else
            local orig = io.open(info.path, 'r')
            if orig then
                local orig_content = orig:read('*a')
                orig:close()
                local bak = io.open(bak_path, 'w+')
                if bak then
                    bak:write(orig_content or '')
                    bak:close()
                end
            end
        end
    end

    local header = info.is_live_gs
        and ('-- Auto-generated by ' .. info.job .. ' GearSwap Architect (updated by QuetzUI)\n')
        or '-- Auto-generated by QuetzUI GearSwap Set Architect\n'
    local body = header .. 'return ' .. serialize_value(data, '') .. '\n'
    local tmp_path = info.path .. '.tmp'

    local f, err = io.open(tmp_path, 'w+')
    if not f then
        local f2, err2 = io.open(info.path, 'w+')
        if not f2 then return false, tostring(err2 or err) end
        f2:write(body)
        f2:close()
        return true
    end
    f:write(body)
    f:close()
    os.remove(info.path)
    local ok = os.rename(tmp_path, info.path)
    if not ok then
        local f2, err2 = io.open(info.path, 'w+')
        if not f2 then return false, tostring(err2) end
        f2:write(body)
        f2:close()
        os.remove(tmp_path)
    end
    return true
end

local function make_gear_value(item_name, aug_str)
    if aug_str and aug_str ~= '' then
        local augs = {}
        for part in aug_str:gmatch('[^,]+') do
            local trimmed = part:match('^%s*(.-)%s*$')
            if trimmed ~= '' then augs[#augs + 1] = trimmed end
        end
        if #augs > 0 then
            return { name = item_name, augments = augs }
        end
    end
    return item_name
end

local function capture_single_slot(eq, slot_id, res, decode_ext_fn)
    local slot_name = SLOT_ID_TO_NAME[slot_id]
    if not slot_name or not eq then return nil end
    local idx = eq[slot_name]
    local bag = eq[slot_name .. '_bag']
    if not idx or idx <= 0 or bag == nil then return nil end
    local entry = windower.ffxi.get_items(bag, idx)
    if type(entry) ~= 'table' or not entry.id or entry.id <= 0 then return nil end
    local it = res.items and res.items[entry.id]
    if not it or not it.en or it.en == '' then return nil end
    local aug_str = ''
    if decode_ext_fn then
        aug_str = decode_ext_fn(entry) or ''
    end
    return make_gear_value(it.en, aug_str)
end

function M.capture_equipped(res, decode_ext_fn)
    local captured = {}
    local all = windower.ffxi.get_items and windower.ffxi.get_items()
    if not all or not all.equipment then return captured end
    for slot_id = 0, 15 do
        local slot_name = SLOT_ID_TO_NAME[slot_id]
        local v = capture_single_slot(all.equipment, slot_id, res, decode_ext_fn)
        if v ~= nil then
            captured[slot_name] = v
        end
    end
    return captured
end

function M.build_catalog(player, res, decode_ext_fn)
    local data, info = M.load_store(player)
    local mjob = info.job
    local sjob = info.sub_job
    local entries = {}
    local seen_ids = {}

    local function add_entry(category, label, path_parts)
        local id = join_path(path_parts)
        if seen_ids[id] then return end
        seen_ids[id] = true
        local tbl = read_table_path(data, path_parts)
        local cnt, summary = count_and_summarize(tbl)
        entries[#entries + 1] = {
            id = id,
            category = category,
            label = label,
            saved_count = cnt,
            summary = summary,
        }
    end

    -- Idle
    local idle_list = { 'Default', 'Regen', 'Refresh' }
    if mjob == 'BST' or mjob == 'PUP' then
        idle_list = { 'Default', 'Regen', 'Pet Regen', 'Hybrid Regen', 'Refresh', 'Pet Refresh' }
    end
    for _, name in ipairs(idle_list) do
        add_entry('Idle', name, { 'Player', 'MainJob', mjob, 'Idle', name })
    end

    -- Offense (Accuracy + Learned WS)
    for _, acc in ipairs({ 'High', 'Med', 'Low' }) do
        add_entry('Offense', 'Accuracy: ' .. acc, { 'Player', 'MainJob', mjob, 'Offense', 'Accuracy', acc })
    end
    add_entry('Offense', 'WS: Default', { 'Player', 'MainJob', mjob, 'Offense', 'WeaponSkills', 'Default' })
    local abilities = windower.ffxi.get_abilities and windower.ffxi.get_abilities() or {}
    local ws_names = {}
    if abilities.weapon_skills and res.weapon_skills then
        for _, ws_id in ipairs(abilities.weapon_skills) do
            local ws = res.weapon_skills[ws_id]
            if ws and ws.en and ws.en ~= '' and ws.en ~= 'Default' then
                ws_names[#ws_names + 1] = ws.en
            end
        end
        table.sort(ws_names)
        for _, ws_name in ipairs(ws_names) do
            add_entry('Offense', 'WS: ' .. ws_name, { 'Player', 'MainJob', mjob, 'Offense', 'WeaponSkills', ws_name })
        end
    end

    -- Defense
    for _, name in ipairs(DEFENSE_SETS) do
        add_entry('Defense', name, { 'Player', 'MainJob', mjob, 'Defense', name })
    end

    -- Spells (Main Job)
    local spell_cats = (mjob == 'BLU') and BLU_SPELL_CATS or SPELL_SCHOOLS
    for _, cat in ipairs(spell_cats) do
        for _, phase in ipairs({ 'Precast', 'Midcast' }) do
            add_entry('Spells', cat .. ' (' .. phase .. ')', { 'Player', 'MainJob', mjob, 'Spells', cat, phase })
        end
    end

    -- Sub Job Spells
    if sjob ~= '' and sjob ~= 'NON' then
        local sub_cat = 'Sub: ' .. sjob
        for _, school in ipairs(SPELL_SCHOOLS) do
            for _, phase in ipairs({ 'Precast', 'Midcast' }) do
                add_entry(sub_cat, school .. ' (' .. phase .. ')', { 'Player', 'SubJob', sjob, 'Spells', school, phase })
            end
        end
    end

    -- Abilities (Learned Job Abilities)
    local ja_names = {}
    local ja_seen = {}
    if abilities.job_abilities and res.job_abilities then
        for _, ja_id in ipairs(abilities.job_abilities) do
            local ja = res.job_abilities[ja_id]
            if ja and ja.en and ja.en ~= '' and ABILITY_TYPES[ja.type] and not ja_seen[ja.en] then
                ja_seen[ja.en] = true
                ja_names[#ja_names + 1] = ja.en
            end
        end
        table.sort(ja_names)
        for _, ja_name in ipairs(ja_names) do
            for _, phase in ipairs({ 'Precast', 'Midcast', 'Aftercast' }) do
                add_entry('Abilities', ja_name .. ' (' .. phase .. ')', { 'Player', 'MainJob', mjob, 'Abilities', ja_name, phase })
            end
        end
    end

    -- Pet (BST)
    if mjob == 'BST' then
        for _, acc in ipairs({ 'High', 'Med', 'Low' }) do
            add_entry('Pet', 'Accuracy: ' .. acc, { 'Pet', 'Offense', 'Accuracy', acc })
        end
        for _, def in ipairs(DEFENSE_SETS) do
            add_entry('Pet', 'Defense: ' .. def, { 'Pet', 'Defense', def })
        end
        for _, rset in ipairs(PET_READY_SETS) do
            add_entry('Pet', rset .. ' (Midcast)', { 'Pet', 'Abilities', rset, 'Midcast' })
        end
    end

    -- Discover any already-saved gear sets in the loaded table so nothing existing is hidden
    local function discover_existing(node, path_parts)
        if type(node) ~= 'table' then return end
        if looks_like_gear_set(node) then
            local id = join_path(path_parts)
            if not seen_ids[id] and path_parts[1] ~= 'ui_config' then
                local category = 'Saved'
                local label = table.concat(path_parts, ' / ')
                if path_parts[1] == 'Player' and path_parts[2] == 'MainJob' and path_parts[4] then
                    category = path_parts[4]
                    local rest = {}
                    for i = 5, #path_parts do rest[#rest + 1] = path_parts[i] end
                    label = (#rest > 0) and table.concat(rest, ' / ') or path_parts[4]
                elseif path_parts[1] == 'Player' and path_parts[2] == 'SubJob' and path_parts[3] then
                    category = 'Sub: ' .. path_parts[3]
                    local rest = {}
                    for i = 4, #path_parts do rest[#rest + 1] = path_parts[i] end
                    label = (#rest > 0) and table.concat(rest, ' / ') or category
                elseif path_parts[1] == 'Pet' or path_parts[1] == 'Automaton' then
                    category = path_parts[1]
                    local rest = {}
                    for i = 2, #path_parts do rest[#rest + 1] = path_parts[i] end
                    label = (#rest > 0) and table.concat(rest, ' / ') or category
                end
                add_entry(category, label, path_parts)
            end
            return
        end
        local keys = {}
        for k in pairs(node) do
            if type(k) == 'string' and k ~= 'ui_config' then
                keys[#keys + 1] = k
            end
        end
        table.sort(keys)
        for _, k in ipairs(keys) do
            local v = node[k]
            if type(v) == 'table' then
                path_parts[#path_parts + 1] = k
                discover_existing(v, path_parts)
                path_parts[#path_parts] = nil
            end
        end
    end
    discover_existing(data, {})

    return {
        source_label = info.source_label,
        path = info.path,
        is_live_gs = info.is_live_gs,
        entries = entries,
    }
end

function M.export_all_to_entry(player, entry_id, res, decode_ext_fn)
    local keys = split_path(entry_id)
    if #keys == 0 then return false, 'No set entry selected', false end
    local data, info = M.load_store(player)
    local parent_keys = {}
    for i = 1, #keys - 1 do parent_keys[i] = keys[i] end
    local parent = ensure_table_path(data, parent_keys)
    local captured = M.capture_equipped(res, decode_ext_fn)
    parent[keys[#keys]] = captured
    local ok, err = M.save_store(data, info)
    if not ok then return false, 'Save failed: ' .. tostring(err), info.is_live_gs end
    local cnt = select(1, count_and_summarize(captured))
    return true, string.format('Saved %d slots -> %s', cnt, keys[#keys]), info.is_live_gs
end

function M.export_slot_to_entry(player, entry_id, slot_id, res, decode_ext_fn)
    local keys = split_path(entry_id)
    local slot_name = SLOT_ID_TO_NAME[slot_id]
    if #keys == 0 or not slot_name then return false, 'Invalid set or slot', false end
    local all = windower.ffxi.get_items and windower.ffxi.get_items()
    if not all or not all.equipment then return false, 'Could not read equipped gear', false end

    local data, info = M.load_store(player)
    local set_tbl = ensure_table_path(data, keys)
    local val = capture_single_slot(all.equipment, slot_id, res, decode_ext_fn)
    set_tbl[slot_name] = val
    local ok, err = M.save_store(data, info)
    if not ok then return false, 'Save failed: ' .. tostring(err), info.is_live_gs end
    local disp = (type(val) == 'table' and val.name) or val or '(cleared)'
    return true, string.format('Saved %s = %s -> %s', slot_name, disp, keys[#keys]), info.is_live_gs
end

function M.clear_entry(player, entry_id)
    local keys = split_path(entry_id)
    if #keys == 0 then return false, 'No set entry selected', false end
    local data, info = M.load_store(player)
    local parent_keys = {}
    for i = 1, #keys - 1 do parent_keys[i] = keys[i] end
    local parent = read_table_path(data, parent_keys)
    if parent then parent[keys[#keys]] = {} end
    local ok, err = M.save_store(data, info)
    if not ok then return false, 'Clear failed: ' .. tostring(err), info.is_live_gs end
    return true, 'Cleared set -> ' .. keys[#keys], info.is_live_gs
end

function M.equip_entry(player, entry_id, res, decode_ext_fn, equip_packet_fn)
    local keys = split_path(entry_id)
    if #keys == 0 then return false, 'No set entry selected' end
    local data = M.load_store(player)
    local set_tbl = read_table_path(data, keys)
    if not set_tbl then return false, 'Set is empty' end

    -- Index owned items by lowercase name for fast lookup
    local by_name = {}
    for _, bag_id in ipairs(EQUIP_BAGS) do
        local bag_tbl = windower.ffxi.get_items(bag_id)
        if type(bag_tbl) == 'table' then
            for idx, entry in ipairs(bag_tbl) do
                if type(entry) == 'table' and entry.id and entry.id > 0 then
                    local it = res.items and res.items[entry.id]
                    if it and it.en and it.slots then
                        local k = it.en:lower()
                        local aug_str = decode_ext_fn and (decode_ext_fn(entry) or '') or ''
                        local list = by_name[k]
                        if not list then list = {}; by_name[k] = list end
                        list[#list + 1] = { bag_id = bag_id, bag_index = idx, aug_str = aug_str }
                    end
                end
            end
        end
    end

    local equipped_count = 0
    local missing = {}
    for _, slot_name in ipairs(SLOTS_ORDER) do
        local spec = set_tbl[slot_name]
        if spec ~= nil then
            local want_name = (type(spec) == 'table' and spec.name) or (type(spec) == 'string' and spec) or ''
            local want_augs = (type(spec) == 'table' and type(spec.augments) == 'table') and spec.augments or nil
            if want_name ~= '' then
                local candidates = by_name[want_name:lower()]
                local match = nil
                if candidates then
                    if want_augs and #want_augs > 0 then
                        local joined = table.concat(want_augs, ', '):lower()
                        for _, c in ipairs(candidates) do
                            if c.aug_str:lower() == joined then
                                match = c
                                break
                            end
                        end
                    end
                    if not match then match = candidates[1] end
                end
                if match then
                    equip_packet_fn(SLOT_NAME_TO_ID[slot_name], match.bag_id, match.bag_index)
                    equipped_count = equipped_count + 1
                else
                    missing[#missing + 1] = slot_name .. ':' .. want_name
                end
            end
        end
    end

    local msg = string.format('Equipped %d slots from %s', equipped_count, keys[#keys])
    if #missing > 0 then
        msg = msg .. string.format(' (%d missing)', #missing)
    end
    return equipped_count > 0, msg
end

local function read_text_file(path)
    local f = io.open(path, 'r')
    if not f then return nil end
    local s = f:read('*a')
    f:close()
    return s
end

local ENGINE_TOKEN_META = {
    interleave = { group = 'Engine', label = 'Toggle Swing Interleaving', desc = 'Swap pet/master swing interleaving on/off' },
    apply      = { group = 'Engine', label = 'Apply Current Set',         desc = 'Re-apply active GearSwap set immediately' },
    sync       = { group = 'Engine', label = 'Sync Engine State',         desc = 'Sync engine editor to current job/subjob' },
    save       = { group = 'Engine', label = 'Save Engine Set',           desc = 'Export currently equipped gear to selected set' },
    resetstats = { group = 'Engine', label = 'Reset Combat Stats',        desc = 'Reset engine DPS/swing statistics' },
    ui         = { group = 'Engine', label = 'Toggle Legacy Engine UI',   desc = 'Show/hide GearSwap engine editor overlay' },
    hud        = { group = 'Engine', label = 'Toggle Legacy Engine HUD',  desc = 'Show/hide GearSwap engine status HUD' },
}

local STANCE_SKIP = {
    off = true, offense = true,
    def = true, defense = true,
    hyb = true, hybrid = true,
    high = true, hi = true,
    med = true, medium = true,
    low = true, lo = true,
    meva = true,
}

function M.build_commands(player)
    local mjob = (player and player.main_job and player.main_job ~= '' and player.main_job:upper()) or 'NON'
    local mjob_l = mjob:lower()
    local pname = (player and player.name and player.name ~= '' and player.name) or ''
    local windower_root = (windower.windower_path or 'C:\\windower\\'):gsub('\\', '/'):gsub('/+$', '')
    local gs_data = windower_root .. '/addons/GearSwap/data'

    local tokens = {}
    local tok_seen = {}
    local function add_tok(t)
        if not t then return end
        local tl = t:lower()
        if tl == '' or tok_seen[tl] then return end
        tok_seen[tl] = true
        tokens[#tokens + 1] = tl
    end

    local source_label = 'GearSwap (' .. mjob .. ')'
    local packets_path = gs_data .. '/' .. mjob_l .. '_engine/packets.lua'
    local packets_src = read_text_file(packets_path)
    if packets_src then
        source_label = mjob .. ' Engine'
        local vblock = packets_src:match('local%s+VALID_TOKENS%s*=%s*(%b{})')
        if vblock then
            for k in vblock:gmatch('([%a_][%w_]*)%s*=%s*true') do
                add_tok(k)
            end
        end
        for k in packets_src:gmatch("tok%s*==%s*'([%a_][%w_]*)'") do
            add_tok(k)
        end
        for k in packets_src:gmatch('tok%s*==%s*"([%a_][%w_]*)"') do
            add_tok(k)
        end
    end

    -- Also scan character/job GearSwap lua for Mote state toggles & explicit self_command tokens
    local mote_states = {}
    local mote_seen = {}
    local job_files = {}
    if pname ~= '' then
        job_files[#job_files + 1] = gs_data .. '/' .. pname .. '_' .. mjob .. '.lua'
    end
    job_files[#job_files + 1] = gs_data .. '/' .. mjob .. '.lua'
    for _, jp in ipairs(job_files) do
        local src = read_text_file(jp)
        if src then
            for st in src:gmatch('state%.([%a_][%w_]*)%s*:%s*options%s*%(') do
                if not mote_seen[st] then
                    mote_seen[st] = true
                    mote_states[#mote_states + 1] = st
                end
            end
            for k in src:gmatch("command%s*==%s*'([%a_][%w_]*)'") do
                add_tok(k)
            end
            for k in src:gmatch('command%s*==%s*"([%a_][%w_]*)"') do
                add_tok(k)
            end
        end
    end

    local commands = {}
    local cmd_seen = {}
    local function push_cmd(group, label, cmd, desc)
        if cmd_seen[cmd] then return end
        cmd_seen[cmd] = true
        commands[#commands + 1] = {
            group   = group,
            label   = label,
            command = cmd,
            desc    = desc or cmd,
        }
    end

    local has_stance = (tok_seen['off'] or tok_seen['offense'] or tok_seen['def'] or tok_seen['defense'] or tok_seen['hyb'] or tok_seen['hybrid']) and true or false
    local has_tier   = (tok_seen['high'] or tok_seen['hi'] or tok_seen['med'] or tok_seen['medium'] or tok_seen['low'] or tok_seen['lo'] or tok_seen['meva']) and true or false

    if has_stance then
        push_cmd('Stance', 'Offense', 'gs c off', 'Switch stance to Offense')
        push_cmd('Stance', 'Defense', 'gs c def', 'Switch stance to Defense')
        push_cmd('Stance', 'Hybrid',  'gs c hyb', 'Switch stance to Hybrid')
    end
    if has_tier then
        push_cmd('Tier', 'Tier: High',    'gs c high', 'Switch accuracy/defense tier to High')
        push_cmd('Tier', 'Tier: Medium',  'gs c med',  'Switch accuracy/defense tier to Med')
        push_cmd('Tier', 'Tier: Low',     'gs c low',  'Switch accuracy/defense tier to Low')
        push_cmd('Tier', 'Defense: MEVA', 'gs c meva', 'Switch defense tier to Magic Evasion')
    end

    -- Known Engine tokens first in clean order
    local ordered_engine = { 'interleave', 'apply', 'sync', 'save', 'resetstats', 'ui', 'hud' }
    for _, tk in ipairs(ordered_engine) do
        if tok_seen[tk] then
            local meta = ENGINE_TOKEN_META[tk]
            push_cmd(meta.group, meta.label, 'gs c ' .. tk, meta.desc)
        end
    end

    -- Any extra discovered custom tokens (ignoring short aliases like il/hi/lo)
    local ALIAS_SKIP = { il = true, hi = true, lo = true, gs = true }
    for _, tk in ipairs(tokens) do
        if not STANCE_SKIP[tk] and not ENGINE_TOKEN_META[tk] and not ALIAS_SKIP[tk] then
            push_cmd('Engine', 'Run: ' .. tk, 'gs c ' .. tk, 'Custom command: gs c ' .. tk)
        end
    end

    -- Mote states discovered from job lua
    for _, st in ipairs(mote_states) do
        push_cmd('Modes', 'Cycle ' .. st, 'gs c cycle ' .. st, 'Cycle Mote state.' .. st)
    end

    -- Core GearSwap commands (always available)
    push_cmd('Core', 'Toggle Main/Sub Lock', 'quetz weaponlock', 'Lock or unlock currently equipped Main & Sub slots in GearSwap')
    push_cmd('Core', 'Reload GearSwap',      'gs reload',        'Reload current job GearSwap file')
    push_cmd('Core', 'Enable All Slots',   'gs enable all','Unlock all equipment slots for GearSwap')
    push_cmd('Core', 'Disable All Slots',  'gs disable all','Lock all equipment slots from GearSwap')
    push_cmd('Core', 'Toggle Show Swaps',  'gs showswaps', 'Toggle swap chat logging')
    push_cmd('Core', 'Toggle Debug Mode',  'gs debugmode', 'Toggle GearSwap debug output')
    push_cmd('Core', 'Export Current Gear','gs export',    'Export equipped gear to GearSwap/data/export')

    return {
        source_label = source_label,
        has_stance   = has_stance,
        has_tier     = has_tier,
        active_mode  = '',
        commands     = commands,
    }
end

return M
