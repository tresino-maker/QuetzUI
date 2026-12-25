_addon.name = 'QuetzUI'
_addon.author = 'QuetzUI'
_addon.version = '0.3.5'
_addon.commands = { 'quetz', 'quetzui' }

local res = require('resources')
local packets = require('packets')
local macro_gen = require('macro_gen')
local quick_engine = require('quick_engine')
local gs_architect = require('gs_architect')
local ok_ext, extdata = pcall(require, 'extdata')
if not ok_ext then extdata = nil end

-- Load permanent thin Host DLL from self-contained libs/ folder
-- Host automatically shadow-copies & loads libs/_QuetzUI_ui.dll for live hot-reload.
local addon_path = windower.addon_path:gsub('\\', '/')
package.cpath = package.cpath .. ';' .. addon_path .. '/libs/?.dll'
local quetz = require('_QuetzUI')

local NUM_BOOKS = 20
local NUM_SETS = 10
local NUM_SLOTS = 10
local bars_file = addon_path .. '/data/bars.lua'
local menu_file = addon_path .. '/data/main_menu.lua'
local saved_sets_file = addon_path .. '/data/saved_sets.lua'

local macro_library = { active_book = 1, books = {} }
local book = { name = 'Book 1', active_set = 1, sets = {} }
local main_menu_items = {}
local native_ready = false
local last_player_sync = 0
local last_entity_sync = 0
local items_dirty = false
local last_items_sync = 0
local equip_dirty = false
local equip_sync_after = 0
local last_equip_sig = ''
local last_equip_poll = 0
local last_buff_sync = 0
local last_recast_sync = 0
local last_map_sync = 0
local last_qb_sync = 0
local last_target_id = 0
local gs_active_mode = ''
local gs_weapons_locked = false
local kbd_blocked_by_quetz = false
local autorun_enabled = false
local autorun_angle = nil

local function get_equipped_main_sub_names()
    local main_name, sub_name = '(none)', '(none)'
    if not (windower.ffxi and windower.ffxi.get_items) then
        return main_name, sub_name
    end
    local ok, all = pcall(windower.ffxi.get_items)
    local eq = ok and all and all.equipment
    if not eq then return main_name, sub_name end
    local function name_for(slot_key)
        local bag = eq[slot_key .. '_bag']
        local idx = eq[slot_key]
        if not bag or not idx or idx <= 0 then return '(none)' end
        local okb, items = pcall(windower.ffxi.get_items, bag)
        local entry = okb and items and items[idx]
        local id = entry and entry.id
        if id and id > 0 and res.items and res.items[id] and res.items[id].en then
            return res.items[id].en
        end
        return '(none)'
    end
    return name_for('main'), name_for('sub')
end

local function set_gs_weapons_locked(locked, announce)
    locked = not not locked
    gs_weapons_locked = locked
    windower.send_command(locked and 'gs disable main sub' or 'gs enable main sub')
    if native_ready then
        quetz.call('set_gs_weapons_locked', locked)
    end
    if announce then
        if locked then
            local m, s = get_equipped_main_sub_names()
            say('Main/Sub Lock: LOCKED (' .. m .. ' / ' .. s .. ')')
        else
            say('Main/Sub Lock: UNLOCKED')
        end
    end
end

local function toggle_gs_weapons_locked(arg)
    local a = arg and arg:lower() or 'toggle'
    local target
    if a == 'on' or a == 'lock' or a == '1' or a == 'true' then
        target = true
    elseif a == 'off' or a == 'unlock' or a == '0' or a == 'false' then
        target = false
    else
        target = not gs_weapons_locked
    end
    set_gs_weapons_locked(target, true)
end
local map_cal = { zone = -1, map_id = -1, mode = 0, uv_x = 0, uv_y = 0, valid = false }

local function set_game_kbd_blocked(block)
    block = not not block
    if block == kbd_blocked_by_quetz then return end
    kbd_blocked_by_quetz = block
    windower.send_command(block and 'keyboard_blockinput 1' or 'keyboard_blockinput 0')
end

-- Buff timers (0x063 order 0x09 + 0x037 vana_offset) & recast peaks
local vana_offset = 572662306 + 1009810800
local buff_timers = nil -- list of { id = N, expires = epoch } once 0x063 v9 seen
local buff_max_dur = {}
local recast_peaks = {}

local DEBUFF_IDS = {
    [1]=true,
    [2]=true,[3]=true,[4]=true,[5]=true,[6]=true,[7]=true,[8]=true,[9]=true,
    [10]=true,[11]=true,[12]=true,[13]=true,[14]=true,[15]=true,[16]=true,
    [17]=true,[18]=true,[19]=true,[20]=true,[21]=true,[22]=true,[23]=true,
    [28]=true,[29]=true,[30]=true,[31]=true,
    [128]=true,[129]=true,[130]=true,[131]=true,[132]=true,[133]=true,
    [134]=true,[135]=true,[136]=true,[137]=true,[138]=true,[139]=true,
    [140]=true,[141]=true,[142]=true,[143]=true,[144]=true,[145]=true,
    [146]=true,[147]=true,[148]=true,[149]=true,
    [156]=true,[157]=true,[167]=true,[168]=true,[174]=true,[175]=true,
    [177]=true,[186]=true,[189]=true,[192]=true,[193]=true,[194]=true,
    [217]=true,[223]=true,
    [259]=true,[260]=true,[261]=true,[262]=true,[263]=true,[264]=true,
    [291]=true,[298]=true,[299]=true,[309]=true,
    [378]=true,[379]=true,[380]=true,
    [386]=true,[387]=true,[388]=true,[389]=true,[390]=true,
    [391]=true,[392]=true,[393]=true,[394]=true,[395]=true,
    [396]=true,[397]=true,[398]=true,[399]=true,[400]=true,
    [404]=true,
    [448]=true,[449]=true,[450]=true,[451]=true,[452]=true,
    [473]=true,[540]=true,
    [557]=true,[558]=true,[559]=true,[560]=true,[561]=true,[562]=true,
    [563]=true,[564]=true,[565]=true,[566]=true,[567]=true,
    [572]=true,[576]=true,[597]=true,[630]=true,[631]=true,
}

-- Canonical FFXI elemental affinity per buff/debuff ID (0=Fire, 1=Ice, 2=Wind, 3=Earth, 4=Lightning, 5=Water, 6=Light, 7=Dark).
local BUFF_ELEMENT = {}
do
    local spell_elem_by_name = {}
    if res.spells then
        for _, sp in pairs(res.spells) do
            if sp.en and type(sp.element) == 'number' and sp.element >= 0 and sp.element <= 7 then
                local base = sp.en:lower():gsub('%s+[ivx]+$', ''):gsub('^%s+', ''):gsub('%s+$', '')
                if base ~= '' and spell_elem_by_name[base] == nil then
                    spell_elem_by_name[base] = sp.element
                end
            end
        end
    end
    if res.buffs then
        for id, b in pairs(res.buffs) do
            if b.en then
                local k = b.en:lower():gsub('%s+[ivx]+$', ''):gsub('^%s+', ''):gsub('%s+$', '')
                if spell_elem_by_name[k] ~= nil then
                    BUFF_ELEMENT[id] = spell_elem_by_name[k]
                end
            end
        end
    end
    local OVERRIDES = {
        -- Fire (0)
        [8]=0,[16]=0,[21]=0,[31]=0,[34]=0,[80]=0,[91]=0,[94]=0,[100]=0,[119]=0,[128]=0,[136]=0,[147]=0,
        [178]=0,[198]=0,[220]=0,[223]=0,[277]=0,[286]=0,[300]=0,[423]=0,[473]=0,[523]=0,[542]=0,[549]=0,[557]=0,[589]=0,
        -- Ice (1)
        [4]=1,[11]=1,[35]=1,[84]=1,[95]=1,[101]=1,[108]=1,[123]=1,[129]=1,[140]=1,[148]=1,[179]=1,[190]=1,
        [278]=1,[301]=1,[404]=1,[424]=1,[524]=1,[546]=1,[551]=1,[556]=1,[562]=1,[564]=1,[566]=1,[590]=1,
        -- Wind (2)
        [6]=2,[12]=2,[29]=2,[33]=2,[36]=2,[66]=2,[71]=2,[83]=2,[92]=2,[96]=2,[102]=2,[110]=2,[122]=2,
        [130]=2,[139]=2,[149]=2,[180]=2,[199]=2,[200]=2,[201]=2,[214]=2,[262]=2,[265]=2,[279]=2,[302]=2,
        [425]=2,[444]=2,[445]=2,[446]=2,[525]=2,[545]=2,[554]=2,[558]=2,[567]=2,[580]=2,[581]=2,[591]=2,[605]=2,[625]=2,
        -- Earth (3)
        [7]=3,[13]=3,[18]=3,[28]=3,[37]=3,[40]=3,[41]=3,[82]=3,[93]=3,[97]=3,[103]=3,[111]=3,[116]=3,[121]=3,
        [131]=3,[138]=3,[146]=3,[174]=3,[181]=3,[194]=3,[197]=3,[219]=3,[280]=3,[303]=3,[426]=3,[458]=3,[471]=3,
        [526]=3,[544]=3,[550]=3,[561]=3,[563]=3,[565]=3,[592]=3,[606]=3,
        -- Lightning (4)
        [10]=4,[38]=4,[81]=4,[90]=4,[98]=4,[104]=4,[120]=4,[132]=4,[137]=4,[167]=4,[182]=4,[281]=4,[304]=4,
        [427]=4,[527]=4,[543]=4,[553]=4,[555]=4,[560]=4,[593]=4,
        -- Water (5)
        [3]=5,[39]=5,[85]=5,[99]=5,[105]=5,[107]=5,[124]=5,[133]=5,[141]=5,[168]=5,[175]=5,[183]=5,[191]=5,
        [282]=5,[305]=5,[428]=5,[528]=5,[540]=5,[547]=5,[552]=5,[559]=5,[573]=5,[594]=5,[597]=5,[630]=5,
        -- Light (6)
        [14]=6,[17]=6,[42]=6,[43]=6,[86]=6,[88]=6,[89]=6,[113]=6,[134]=6,[142]=6,[156]=6,[184]=6,[192]=6,[193]=6,
        [195]=6,[196]=6,[218]=6,[222]=6,[228]=6,[233]=6,[234]=6,[274]=6,[275]=6,[306]=6,[358]=6,[401]=6,[422]=6,
        [453]=6,[459]=6,[477]=6,[529]=6,[539]=6,[541]=6,[568]=6,[577]=6,[595]=6,[604]=6,[607]=6,
        -- Dark (7)
        [1]=7,[2]=7,[5]=7,[9]=7,[15]=7,[19]=7,[20]=7,[23]=7,[30]=7,[106]=7,[109]=7,[135]=7,[144]=7,[145]=7,
        [173]=7,[177]=7,[185]=7,[221]=7,[259]=7,[260]=7,[261]=7,[263]=7,[288]=7,[307]=7,[359]=7,[402]=7,
        [429]=7,[430]=7,[530]=7,[596]=7,[631]=7,
    }
    for id, el in pairs(OVERRIDES) do
        BUFF_ELEMENT[id] = el
    end
end

local function u16_le(s, pos)
    if not s then return 0 end
    local b1, b2 = s:byte(pos, pos + 1)
    if not b2 then return 0 end
    return b1 + b2 * 256
end

local function u32_le(s, pos)
    if not s then return 0 end
    local b1, b2, b3, b4 = s:byte(pos, pos + 3)
    if not b4 then return 0 end
    return b1 + b2 * 256 + b3 * 65536 + b4 * 16777216
end

local function fmt_commas(n)
    local s = tostring(math.floor(math.abs(n or 0) + 0.5))
    local out = s:reverse():gsub('(%d%d%d)', '%1,'):reverse():gsub('^,', '')
    return out
end

-- Build one-time recast ID -> name/base lookup maps from Windower resources
local SPELL_RECAST_NAME = {}
local SPELL_RECAST_BASE = {}
local ABIL_RECAST_NAME  = {}
do
    if res.spells then
        for _, sp in pairs(res.spells) do
            if sp.recast_id and sp.en and sp.en ~= '' then
                if not SPELL_RECAST_NAME[sp.recast_id] then
                    SPELL_RECAST_NAME[sp.recast_id] = sp.en
                    SPELL_RECAST_BASE[sp.recast_id] = sp.recast or 0
                end
            end
        end
    end
    if res.ability_recasts then
        for id, ar in pairs(res.ability_recasts) do
            if ar.en and ar.en ~= '' then
                ABIL_RECAST_NAME[id] = ar.en
            end
        end
    end
    if res.job_abilities then
        for _, ja in pairs(res.job_abilities) do
            if ja.recast_id and ja.en and ja.en ~= '' and not ABIL_RECAST_NAME[ja.recast_id] then
                ABIL_RECAST_NAME[ja.recast_id] = ja.en
            end
        end
    end
end

local KIND_SELF   = 0
local KIND_PARTY  = 1
local KIND_ENEMY  = 2
local KIND_NPC    = 3
local KIND_PLAYER = 4

local DIK_TO_SLOT = {
    [2] = 1, [3] = 2, [4] = 3, [5] = 4, [6] = 5,
    [7] = 6, [8] = 7, [9] = 8, [10] = 9, [11] = 10,
}
local DIK_ESC   = 1
local DIK_TAB      = 15
local DIK_MINUS    = 12
local DIK_ENTER    = 28
local DIK_F4       = 62
local DIK_F5       = 63
local DIK_F6       = 64
local DIK_F7       = 65
local DIK_F8       = 66
local DIK_F9       = 67
local DIK_F10      = 68
local DIK_SUBTRACT = 74
local DIK_UP       = 200
local DIK_DOWN     = 208

local function say(msg)
    windower.add_to_chat(207, '[QuetzUI] ' .. tostring(msg))
end

local function lua_escape(str)
    return (tostring(str or ''):gsub('\\', '\\\\'):gsub('"', '\\"'):gsub('\n', '\\n'):gsub('\r', ''))
end

local function ensure_book_shape(b, idx)
    if type(b) ~= 'table' then b = {} end
    if type(b.name) ~= 'string' or b.name == '' then
        b.name = 'Book ' .. tostring(idx or 1)
    end
    if type(b.active_set) ~= 'number' or b.active_set < 1 or b.active_set > NUM_SETS then
        b.active_set = 1
    end
    if type(b.sets) ~= 'table' then b.sets = {} end
    for s = 1, NUM_SETS do
        if type(b.sets[s]) ~= 'table' then b.sets[s] = {} end
        if type(b.sets[s].ctrl) ~= 'table' then b.sets[s].ctrl = {} end
        if type(b.sets[s].alt) ~= 'table' then b.sets[s].alt = {} end
    end
    return b
end

local function ensure_library_shape(data)
    local lib = { active_book = 1, books = {} }
    if type(data) == 'table' then
        if type(data.books) == 'table' then
            if type(data.active_book) == 'number' and data.active_book >= 1 and data.active_book <= NUM_BOOKS then
                lib.active_book = math.floor(data.active_book)
            end
            for b = 1, NUM_BOOKS do
                lib.books[b] = ensure_book_shape(data.books[b], b)
            end
            return lib
        elseif type(data.sets) == 'table' then
            -- Seamless migration from legacy single-book data/bars.lua
            lib.books[1] = ensure_book_shape({ name = 'Book 1', active_set = data.active_set, sets = data.sets }, 1)
        end
    end
    for b = 1, NUM_BOOKS do
        if not lib.books[b] then
            lib.books[b] = ensure_book_shape({}, b)
        end
    end
    return lib
end

local function sync_macro_book_to_native()
    if not native_ready then return end
    local names = {}
    for b = 1, NUM_BOOKS do
        names[b] = (macro_library.books[b] and macro_library.books[b].name) or ('Book ' .. b)
    end
    quetz.set_macro_book(book)
    quetz.set_active_set(book.active_set)
    quetz.call('set_macro_books_meta', {
        active_book = macro_library.active_book,
        names = names,
    })
end

local function load_bars()
    local chunk = loadfile(bars_file)
    if chunk then
        local ok, data = pcall(chunk)
        macro_library = ensure_library_shape((ok and type(data) == 'table') and data or {})
    else
        macro_library = ensure_library_shape({})
    end
    book = macro_library.books[macro_library.active_book]
    sync_macro_book_to_native()
end

local function book_has_any_slot(bdata)
    if not bdata or type(bdata.sets) ~= 'table' then return false end
    for s = 1, NUM_SETS do
        local sd = bdata.sets[s]
        if sd then
            for _, pal in ipairs({ 'ctrl', 'alt' }) do
                local pd = sd[pal]
                if pd then
                    for k = 1, NUM_SLOTS do
                        if pd[k] and pd[k].command and pd[k].command ~= '' then
                            return true
                        end
                    end
                end
            end
        end
    end
    return false
end

local function save_bars()
    local f = io.open(bars_file, 'w')
    if not f then
        say('Failed to write ' .. bars_file)
        return false
    end
    if native_ready then
        book.active_set = quetz.get_active_set() or book.active_set
    end
    macro_library.books[macro_library.active_book] = book
    f:write('-- QuetzUI 20-book macro library (auto-saved by //quetz assign / add / setslot / clear / book / renamebook)\n')
    f:write('return {\n')
    f:write('    active_book = ' .. tostring(macro_library.active_book) .. ',\n')
    f:write('    books = {\n')
    for b = 1, NUM_BOOKS do
        local bd = macro_library.books[b]
        local def_name = 'Book ' .. tostring(b)
        if bd and (b == macro_library.active_book or bd.name ~= def_name or book_has_any_slot(bd)) then
            f:write(('        [%d] = {\n'):format(b))
            f:write(('            name = "%s",\n'):format(lua_escape(bd.name)))
            f:write(('            active_set = %d,\n'):format(bd.active_set or 1))
            f:write('            sets = {\n')
            for s = 1, NUM_SETS do
                local sd = bd.sets[s]
                local has_any = false
                for _, pal in ipairs({ 'ctrl', 'alt' }) do
                    for k = 1, NUM_SLOTS do
                        if sd[pal][k] and sd[pal][k].command and sd[pal][k].command ~= '' then
                            has_any = true; break
                        end
                    end
                    if has_any then break end
                end
                if has_any then
                    f:write(('                [%d] = {\n'):format(s))
                    for _, pal in ipairs({ 'ctrl', 'alt' }) do
                        local pal_has = false
                        for k = 1, NUM_SLOTS do
                            if sd[pal][k] and sd[pal][k].command and sd[pal][k].command ~= '' then
                                pal_has = true; break
                            end
                        end
                        if pal_has then
                            f:write(('                    %s = {\n'):format(pal))
                            for k = 1, NUM_SLOTS do
                                local sl = sd[pal][k]
                                if sl and sl.command and sl.command ~= '' then
                                    f:write(('                        [%d] = { label = "%s", command = "%s", tooltip = "%s", kind = "%s", target = "%s", recast = "" },\n'):format(
                                        k, lua_escape(sl.label), lua_escape(sl.command),
                                        lua_escape(sl.tooltip), lua_escape(sl.kind), lua_escape(sl.target)))
                                end
                            end
                            f:write('                    },\n')
                        end
                    end
                    f:write('                },\n')
                end
            end
            f:write('            },\n')
            f:write('        },\n')
        end
    end
    f:write('    },\n')
    f:write('}\n')
    f:close()
    return true
end

local function switch_macro_book(arg)
    if native_ready then
        book.active_set = quetz.get_active_set() or book.active_set
    end
    local target = nil
    local a = arg and tostring(arg):gsub('^%s+', ''):gsub('%s+$', '') or ''
    local al = a:lower()
    if al == 'next' or al == '+' then
        target = (macro_library.active_book % NUM_BOOKS) + 1
    elseif al == 'prev' or al == '-' then
        target = ((macro_library.active_book - 2) % NUM_BOOKS) + 1
    else
        local num = tonumber(a)
        if num and num >= 1 and num <= NUM_BOOKS then
            target = math.floor(num)
        elseif al ~= '' then
            for b = 1, NUM_BOOKS do
                if macro_library.books[b].name:lower() == al then
                    target = b; break
                end
            end
        end
    end
    if not target then
        say('Usage: //quetz book <1-' .. NUM_BOOKS .. '|next|prev|<name>>')
        return
    end
    macro_library.active_book = target
    book = macro_library.books[target]
    save_bars()
    sync_macro_book_to_native()
    say(('Macro Book %d: %s (Set %d)'):format(target, book.name, book.active_set))
end

local function rename_active_book(raw_name)
    local nm = tostring(raw_name or ''):gsub('^"(.*)"$', '%1'):gsub('^%s+', ''):gsub('%s+$', '')
    if nm == '' then
        nm = 'Book ' .. tostring(macro_library.active_book)
    end
    book.name = nm:sub(1, 28)
    macro_library.books[macro_library.active_book] = book
    save_bars()
    sync_macro_book_to_native()
    say(('Renamed Book %d -> "%s"'):format(macro_library.active_book, book.name))
end

local function sync_party_state()
    local player = windower.ffxi.get_player()
    local party = windower.ffxi.get_party() or {}
    local info = windower.ffxi.get_info()
    local zone = info and info.zone or -1
    local leader_id = party.party1_leader or 0
    local members = {}

    for i = 0, 5 do
        local key = 'p' .. i
        local pm = party[key]
        if pm and pm.name and pm.name ~= '' then
            local mob = pm.mob
            local id = (mob and mob.id) or 0
            local in_zone = (pm.zone == zone)
            local is_self = (i == 0) or (player and id ~= 0 and id == player.id)
            local hp = pm.hp or 0
            local hpp = pm.hpp or 0
            local mp = pm.mp or 0
            local mpp = pm.mpp or 0
            local tp = pm.tp or 0
            local is_trust = (mob and mob.is_npc == true and mob.spawn_type == 14) or false

            if is_self and player then
                if id == 0 then id = player.id or 0 end
                if player.vitals then
                    hp = player.vitals.hp or hp
                    hpp = player.vitals.hpp or hpp
                    mp = player.vitals.mp or mp
                    mpp = player.vitals.mpp or mpp
                    tp = player.vitals.tp or tp
                end
                in_zone = true
            end

            members[#members + 1] = {
                id        = id,
                name      = pm.name,
                hp        = hp,
                hpp       = hpp,
                mp        = mp,
                mpp       = mpp,
                tp        = tp,
                in_zone   = in_zone,
                is_self   = is_self and true or false,
                is_leader = (leader_id ~= 0 and id == leader_id) and true or false,
                is_trust  = is_trust,
            }
        elseif i == 0 and player and player.name and player.name ~= '' then
            local v = player.vitals or {}
            members[#members + 1] = {
                id        = player.id or 0,
                name      = player.name,
                hp        = v.hp or 0,
                hpp       = v.hpp or 0,
                mp        = v.mp or 0,
                mpp       = v.mpp or 0,
                tp        = v.tp or 0,
                in_zone   = true,
                is_self   = true,
                is_leader = false,
                is_trust  = false,
            }
        end
    end

    quetz.call('set_party', members)
end

local function sync_player_state()
    local player = windower.ffxi.get_player()
    if not player then return end
    local mob = windower.ffxi.get_mob_by_target('t')
    local mj = res.jobs[player.main_job_id]
    local sj = res.jobs[player.sub_job_id]
    local info = windower.ffxi.get_info()
    local zres = info and info.zone and res.zones and res.zones[info.zone]
    local all_items = windower.ffxi.get_items and windower.ffxi.get_items() or nil
    quetz.set_player_state({
        name           = player.name or '',
        main_job       = mj and mj.ens or tostring(player.main_job_id or ''),
        main_job_level = player.main_job_level or 0,
        sub_job        = sj and sj.ens or '',
        sub_job_level  = player.sub_job_level or 0,
        hp             = player.vitals and player.vitals.hp or 0,
        max_hp         = player.vitals and player.vitals.max_hp or 0,
        mp             = player.vitals and player.vitals.mp or 0,
        max_mp         = player.vitals and player.vitals.max_mp or 0,
        tp             = player.vitals and player.vitals.tp or 0,
        status         = player.status or 0,
        target_locked  = (player.target_locked == true),
        target_index   = player.target_index or 0,
        zone           = (zres and zres.en) or '',
        gil            = (all_items and all_items.gil) or 0,
        target_name    = mob and mob.name or '',
        target_hpp     = mob and mob.hpp or 0,
    })
    sync_party_state()
end

local SPELL_SKILL_LABEL = {
    [32] = 'Divine',
    [33] = 'Healing',
    [34] = 'Enhancing',
    [35] = 'Enfeebling',
    [36] = 'Elemental',
    [37] = 'Dark',
    [38] = 'Summoning',
    [39] = 'Ninjutsu',
    [40] = 'Song',
    [43] = 'Blue Magic',
    [44] = 'Geomancy',
}

local function sync_learned_actions()
    local player = windower.ffxi.get_player()
    if not player then return end

    local mjob = player.main_job_id
    local mlvl = player.main_job_level or 0
    local sjob = player.sub_job_id
    local slvl = player.sub_job_level or 0
    local mj = res.jobs[mjob]

    local jp_spent = 0
    if mj and mj.ens and player.job_points then
        local jpt = player.job_points[mj.ens:lower()]
        if jpt and type(jpt.jp_spent) == 'number' then
            jp_spent = jpt.jp_spent
        end
    end

    local blu_set = {}
    local has_blu_set = false
    if mjob == 16 and windower.ffxi.get_mjob_data then
        local md = windower.ffxi.get_mjob_data()
        if md and type(md.spells) == 'table' then
            for _, sid in pairs(md.spells) do
                if sid and sid > 0 then
                    blu_set[sid] = true
                    has_blu_set = true
                end
            end
        end
    end
    if sjob == 16 and windower.ffxi.get_sjob_data then
        local sd = windower.ffxi.get_sjob_data()
        if sd and type(sd.spells) == 'table' then
            for _, sid in pairs(sd.spells) do
                if sid and sid > 0 then
                    blu_set[sid] = true
                    has_blu_set = true
                end
            end
        end
    end

    local spells, trusts, jas, wss = {}, {}, {}, {}

    local known_spells = windower.ffxi.get_spells() or {}
    for id, learned in pairs(known_spells) do
        if learned then
            local sp = res.spells[id]
            if sp and sp.en and sp.en ~= '' and not sp.unlearnable then
                local lvl_m = sp.levels and sp.levels[mjob]
                local lvl_s = sp.levels and sp.levels[sjob]
                local can_cast_main = lvl_m and (lvl_m <= mlvl or (lvl_m >= 100 and jp_spent >= lvl_m))
                local can_cast_sub = lvl_s and lvl_s <= slvl
                local can_cast = can_cast_main or can_cast_sub
                if sp.type == 'Trust' then
                    trusts[#trusts + 1] = {
                        kind    = 'trust',
                        name    = sp.en,
                        label   = macro_gen.make_short_label(sp.en),
                        command = ('input /magic "%s" <me>'):format(sp.en),
                        target  = '<me>',
                        tooltip = 'Trust Magic',
                        mp_cost = sp.mp_cost or 0,
                        tp_cost = 0,
                    }
                elseif can_cast and (sp.type ~= 'BlueMagic' or not has_blu_set or blu_set[id]) then
                    local tgt = macro_gen.default_target(sp.targets)
                    spells[#spells + 1] = {
                        kind    = 'spell',
                        name    = sp.en,
                        label   = macro_gen.make_short_label(sp.en),
                        command = ('input %s "%s" %s'):format(sp.prefix or '/magic', sp.en, tgt),
                        target  = tgt,
                        tooltip = (sp.skill and SPELL_SKILL_LABEL[sp.skill]) or sp.type or 'Spell',
                        mp_cost = sp.mp_cost or 0,
                        tp_cost = 0,
                        element = (type(sp.element) == 'number' and sp.element >= 0 and sp.element <= 7) and sp.element or -1,
                    }
                end
            end
        end
    end

    local abils = windower.ffxi.get_abilities() or {}
    if abils.job_abilities then
        for _, id in ipairs(abils.job_abilities) do
            local ja = res.job_abilities[id]
            if ja and ja.en and ja.en ~= '' then
                local tgt = macro_gen.default_target(ja.targets)
                jas[#jas + 1] = {
                    kind    = 'ja',
                    name    = ja.en,
                    label   = macro_gen.make_short_label(ja.en),
                    command = ('input %s "%s" %s'):format(ja.prefix or '/jobability', ja.en, tgt),
                    target  = tgt,
                    tooltip = ja.type or 'Job Ability',
                    mp_cost = ja.mp_cost or 0,
                    tp_cost = ja.tp_cost or 0,
                }
            end
        end
    end
    if abils.weapon_skills then
        for _, id in ipairs(abils.weapon_skills) do
            local ws = res.weapon_skills[id]
            if ws and ws.en and ws.en ~= '' then
                local tgt = macro_gen.default_target(ws.targets)
                wss[#wss + 1] = {
                    kind    = 'ws',
                    name    = ws.en,
                    label   = macro_gen.make_short_label(ws.en),
                    command = ('input %s "%s" %s'):format(ws.prefix or '/weaponskill', ws.en, tgt),
                    target  = tgt,
                    tooltip = 'Weapon Skill',
                    mp_cost = 0,
                    tp_cost = 1000,
                }
            end
        end
    end

    local by_name = function(a, b) return a.name < b.name end
    table.sort(spells, by_name)
    table.sort(trusts, by_name)
    table.sort(jas, by_name)
    table.sort(wss, by_name)

    quetz.set_learned_actions({
        spells        = spells,
        trusts        = trusts,
        job_abilities = jas,
        weapon_skills = wss,
    })
end

local function classify_mob(m, player_id)
    if player_id and m.id == player_id then return KIND_SELF end
    if m.in_party then return KIND_PARTY end
    if not m.is_npc then return KIND_PLAYER end
    if m.spawn_type == 16 then return KIND_ENEMY end
    return KIND_NPC
end

local function sync_entities()
    local player = windower.ffxi.get_player()
    local me = windower.ffxi.get_mob_by_target('me')
    if not player or not me then return end

    local t = windower.ffxi.get_mob_by_target('t')
    local target_id = t and t.id or 0
    last_target_id = target_id
    local mobs = windower.ffxi.get_mob_array()
    local max_dist_sq = 50 * 50

    local list = {}
    for _, m in pairs(mobs) do
        if m and m.valid_target and m.name and m.name ~= '' and m.distance <= max_dist_sq then
            local kind = classify_mob(m, player.id)
            list[#list + 1] = {
                id         = m.id,
                index      = m.index or 0,
                name       = m.name,
                hpp        = m.hpp or 0,
                distance   = math.sqrt(m.distance),
                x          = m.x or 0,
                y          = m.y or 0,
                z          = m.z or 0,
                model_size = m.model_size or 0,
                kind       = kind,
                claim_id   = m.claim_id or 0,
                status     = m.status or 0,
                in_party   = (m.in_party == true) or (kind == KIND_SELF),
            }
        end
    end

    table.sort(list, function(a, b) return a.distance < b.distance end)
    if #list > 50 then
        local trimmed = {}
        for i = 1, 50 do trimmed[i] = list[i] end
        list = trimmed
    end
    if target_id ~= 0 and t and t.name and t.name ~= '' then
        local found = false
        for i = 1, #list do
            if list[i].id == target_id then
                found = true
                break
            end
        end
        if not found then
            local kind = classify_mob(t, player.id)
            list[#list + 1] = {
                id         = t.id,
                index      = t.index or 0,
                name       = t.name,
                hpp        = t.hpp or 0,
                distance   = math.sqrt(t.distance or 0),
                x          = t.x or 0,
                y          = t.y or 0,
                z          = t.z or 0,
                model_size = t.model_size or 0,
                kind       = kind,
                claim_id   = t.claim_id or 0,
                status     = t.status or 0,
                in_party   = (t.in_party == true) or (kind == KIND_SELF),
            }
        end
    end
    quetz.set_entities(list, target_id, me.x or 0, me.y or 0, me.z or 0)
end

local EQUIP_SLOTS = {
    'main', 'sub', 'range', 'ammo', 'head', 'body', 'hands', 'legs',
    'feet', 'neck', 'waist', 'left_ear', 'right_ear', 'left_ring', 'right_ring', 'back',
}

local function sync_usable_items()
    if not windower.ffxi.get_items then return end
    local all_items = windower.ffxi.get_items()
    if not all_items then return end

    local agg = {}
    local function add_entry(it, count, source)
        if not it or not it.en or it.en == '' then return end
        local key = source .. ':' .. it.en
        local cur = agg[key]
        if cur then
            cur.count = cur.count + count
        else
            local tgt = macro_gen.default_target(it.targets)
            agg[key] = {
                kind    = 'item',
                name    = it.en,
                label   = macro_gen.make_short_label(it.en),
                command = ('input /item "%s" %s'):format(it.en, tgt),
                target  = tgt,
                tooltip = source,
                count   = count,
                mp_cost = 0,
                tp_cost = 0,
            }
        end
    end

    -- Bag 0: Inventory consumables
    local inv = windower.ffxi.get_items(0)
    if type(inv) == 'table' then
        for _, entry in ipairs(inv) do
            if type(entry) == 'table' and entry.id and entry.id > 0 and entry.count and entry.count > 0 then
                local it = res.items[entry.id]
                if it and it.category == 'Usable' then
                    add_entry(it, entry.count, 'Inventory')
                end
            end
        end
    end

    -- Bag 3: Temporary items
    local temp = windower.ffxi.get_items(3)
    if type(temp) == 'table' then
        for _, entry in ipairs(temp) do
            if type(entry) == 'table' and entry.id and entry.id > 0 and entry.count and entry.count > 0 then
                local it = res.items[entry.id]
                if it and (it.category == 'Usable' or it.cast_time) then
                    add_entry(it, entry.count, 'Temporary')
                end
            end
        end
    end

    -- Currently equipped enchanted gear with charges
    local eq = all_items.equipment
    if type(eq) == 'table' then
        local seen_eq = {}
        for _, slot in ipairs(EQUIP_SLOTS) do
            local idx = eq[slot]
            local bag = eq[slot .. '_bag']
            if idx and idx > 0 and bag ~= nil then
                local entry = windower.ffxi.get_items(bag, idx)
                if type(entry) == 'table' and entry.id and entry.id > 0 then
                    local it = res.items[entry.id]
                    if it and it.max_charges and it.max_charges > 0 and it.cast_time and not seen_eq[it.en] then
                        seen_eq[it.en] = true
                        add_entry(it, 1, 'Equipped')
                    end
                end
            end
        end
    end

    local items = {}
    for _, v in pairs(agg) do
        items[#items + 1] = v
    end
    table.sort(items, function(a, b)
        if a.tooltip ~= b.tooltip then
            local order = { Equipped = 1, Temporary = 2, Inventory = 3 }
            return (order[a.tooltip] or 9) < (order[b.tooltip] or 9)
        end
        return a.name < b.name
    end)

    quetz.call('set_usable_items', items)
end

local function parse_0x037(data)
    if not data or #data < 0x45 then return end
    local vana_t = u32_le(data, 0x3D)
    local vana_dt = u32_le(data, 0x41)
    if vana_dt > 0 then
        local off = os.time() - (((vana_dt * 60 - vana_t) % 4294967296) / 60)
        if off > 1000000000 and off < 2500000000 then
            vana_offset = off
        end
    end
end

local function parse_0x063(data)
    if not data or #data < 0xC8 or data:byte(5) ~= 0x09 then return false end
    -- Skip all-zero post-zone placeholder packet
    if data:sub(0x49, 0xC8) == string.char(0):rep(128) then return false end
    local now_epoch = os.time()
    local list = {}
    for i = 1, 32 do
        local bid = u16_le(data, i * 2 + 7)
        if bid ~= 0 and bid ~= 255 then
            local raw_t = u32_le(data, i * 4 + 0x45) / 60
            local exp = raw_t + vana_offset
            local rem = exp - now_epoch
            if rem > 0 and rem < 86400 then
                local prev = buff_max_dur[bid] or 0
                if rem > prev then buff_max_dur[bid] = rem end
            end
            list[#list + 1] = { id = bid, expires = exp }
        end
    end
    buff_timers = list
    return true
end

local function sync_buffs()
    local now_epoch = os.time()
    local out = {}

    -- Build per-buff-id expiration queues from 0x063 v9 packet timers
    local timer_queues = {}
    if buff_timers then
        for i = 1, #buff_timers do
            local bt = buff_timers[i]
            local q = timer_queues[bt.id]
            if not q then q = {}; timer_queues[bt.id] = q end
            q[#q + 1] = bt.expires
        end
    end

    local function push_buff(bid, expires)
        local bres = res.buffs[bid]
        local name = (bres and bres.en) or ('Buff ' .. tostring(bid))
        local rem = -1
        if expires then
            local r = expires - now_epoch
            if r >= -2 and r <= 86400 then
                rem = (r < 0) and 0 or r
            end
        end
        local dur = (rem >= 0) and (buff_max_dur[bid] or rem) or 0
        out[#out + 1] = {
            id        = bid,
            name      = name,
            remaining = rem,
            duration  = dur,
            is_debuff = DEBUFF_IDS[bid] == true,
            element   = BUFF_ELEMENT[bid] or -1,
        }
    end

    -- Authoritative merge: player.buffs catches ALL active buffs & debuffs immediately
    local player = windower.ffxi.get_player()
    if player and type(player.buffs) == 'table' then
        for _, bid in ipairs(player.buffs) do
            if bid and bid > 0 and bid ~= 255 then
                local q = timer_queues[bid]
                local exp = nil
                if q and #q > 0 then
                    exp = table.remove(q, 1)
                end
                push_buff(bid, exp)
            end
        end
    elseif buff_timers then
        for i = 1, #buff_timers do
            push_buff(buff_timers[i].id, buff_timers[i].expires)
        end
    end

    quetz.call('set_buffs', out)
end

local function bootstrap_buff_packets()
    if windower.packets and windower.packets.last_incoming then
        local p37 = windower.packets.last_incoming(0x037)
        if p37 then parse_0x037(p37) end
        local p63 = windower.packets.last_incoming(0x063)
        if p63 then parse_0x063(p63) end
    end
end

local function sync_recasts()
    local out = {}
    local seen = {}

    if windower.ffxi.get_spell_recasts then
        local sr = windower.ffxi.get_spell_recasts() or {}
        for rid, ticks in pairs(sr) do
            local rem = (type(ticks) == 'number') and (ticks / 60.0) or 0
            if rem > 0.05 then
                local key = 'spell:' .. rid
                seen[key] = true
                local peak = recast_peaks[key] or 0
                if rem > peak then peak = rem; recast_peaks[key] = peak end
                local total = math.max(peak, SPELL_RECAST_BASE[rid] or rem)
                out[#out + 1] = {
                    kind      = 'spell',
                    id        = rid,
                    name      = SPELL_RECAST_NAME[rid] or ('Spell ' .. rid),
                    remaining = rem,
                    total     = total,
                }
            end
        end
    end

    if windower.ffxi.get_ability_recasts then
        local ar = windower.ffxi.get_ability_recasts() or {}
        for rid, sec in pairs(ar) do
            local rem = (type(sec) == 'number') and sec or 0
            if rem > 0.05 then
                local key = 'ja:' .. rid
                seen[key] = true
                local peak = recast_peaks[key] or 0
                if rem > peak then peak = rem; recast_peaks[key] = peak end
                out[#out + 1] = {
                    kind      = 'ja',
                    id        = rid,
                    name      = ABIL_RECAST_NAME[rid] or ('Ability ' .. rid),
                    remaining = rem,
                    total     = math.max(peak, rem),
                }
            end
        end
    end

    for k in pairs(recast_peaks) do
        if not seen[k] then recast_peaks[k] = nil end
    end

    table.sort(out, function(a, b) return a.remaining < b.remaining end)
    quetz.call('set_recasts', out)
end

local function get_party_id_set()
    local set = {}
    local party = windower.ffxi.get_party() or {}
    local keys = { 'p0','p1','p2','p3','p4','p5','a10','a11','a12','a13','a14','a15','a20','a21','a22','a23','a24','a25' }
    for _, k in ipairs(keys) do
        local pm = party[k]
        if pm and pm.mob and pm.mob.id then
            set[pm.mob.id] = true
        end
    end
    local player = windower.ffxi.get_player()
    if player and player.id then set[player.id] = true end
    return set
end

local function summarize_action_effect(act, party_ids)
    local targets = act.targets
    if not targets or #targets == 0 then return '' end
    local n_tgt = #targets
    local aoe = (n_tgt > 1) and (' (x' .. n_tgt .. ')') or ''
    local first_t = targets[1]
    local a = first_t and first_t.actions and first_t.actions[1]
    if not a then return '' end

    local msg_id = a.message or 0
    local param = a.param or 0
    local msg = res.action_messages and res.action_messages[msg_id]
    local mtxt = (msg and msg.en) or ''
    local mlow = mtxt:lower()

    if mlow:find('magic burst') and param > 0 then
        return ('MB %s dmg%s'):format(fmt_commas(param), aoe)
    end
    if mlow:find('recovers') and mlow:find('hp') and param > 0 then
        return ('+%s HP%s'):format(fmt_commas(param), aoe)
    end
    if mlow:find('recovers') and mlow:find('mp') and param > 0 then
        return ('+%s MP%s'):format(fmt_commas(param), aoe)
    end
    if mlow:find('takes') and mlow:find('damage') and param > 0 then
        return ('%s dmg%s'):format(fmt_commas(param), aoe)
    end
    if mlow:find('resists') then
        return 'Resisted' .. aoe
    end
    if mlow:find('no effect') then
        return 'No effect' .. aoe
    end
    if mlow:find('misses') or mlow:find('evades') then
        return 'Miss' .. aoe
    end
    if mlow:find('shadows') and mlow:find('absorbs') then
        return 'Shadow' .. aoe
    end
    if (mlow:find('gains the effect') or mlow:find('is ${status}')) and param > 0 then
        local br = res.buffs and res.buffs[param]
        local bname = (br and br.en) or ('Status ' .. param)
        return '+' .. bname .. aoe
    end
    if mlow:find('loses the effect') and param > 0 then
        local br = res.buffs and res.buffs[param]
        return '-' .. ((br and br.en) or ('Status ' .. param)) .. aoe
    end
    if param > 0 and (msg_id == 2 or msg_id == 185 or msg_id == 264 or msg_id == 317 or msg_id == 110) then
        return ('%s dmg%s'):format(fmt_commas(param), aoe)
    end
    if param > 0 and msg_id == 7 then
        return ('+%s HP%s'):format(fmt_commas(param), aoe)
    end
    return aoe:sub(2)
end

local EQUIP_BAGS = {
    { id = 0,  short = 'Inv' },
    { id = 8,  short = 'W1'  },
    { id = 10, short = 'W2'  },
    { id = 11, short = 'W3'  },
    { id = 12, short = 'W4'  },
    { id = 13, short = 'W5'  },
    { id = 14, short = 'W6'  },
    { id = 15, short = 'W7'  },
    { id = 16, short = 'W8'  },
}

local BAG_SHORT_BY_ID = {}
for _, b in ipairs(EQUIP_BAGS) do BAG_SHORT_BY_ID[b.id] = b.short end

local function decode_item_ext(entry)
    local aug_str = ''
    local charges = -1
    if extdata and entry and entry.extdata and #entry.extdata == 24 then
        local ok, dec = pcall(extdata.decode, entry)
        if ok and type(dec) == 'table' then
            if type(dec.augments) == 'table' then
                local parts = {}
                for _, a in ipairs(dec.augments) do
                    if type(a) == 'string' and a ~= '' and a ~= 'none' then
                        parts[#parts + 1] = a
                    end
                end
                if #parts > 0 then aug_str = table.concat(parts, ', ') end
            end
            if type(dec.charges_remaining) == 'number' then
                charges = dec.charges_remaining
            end
        end
    end
    return aug_str, charges
end

local function compute_slot_mask(it)
    if not it or not it.slots then return 0 end
    if type(it.slots) == 'number' then return it.slots end
    local mask = 0
    if type(it.slots) == 'table' then
        for slot_idx, enabled in pairs(it.slots) do
            if enabled and type(slot_idx) == 'number' and slot_idx >= 0 and slot_idx < 16 then
                mask = mask + (2 ^ slot_idx)
            end
        end
    end
    return mask
end

local function job_can_equip(it, mjob, mlvl)
    if not it then return false end
    if it.level and mlvl and mlvl > 0 and it.level > mlvl then return false end
    if it.jobs and mjob and mjob > 0 then
        if type(it.jobs) == 'table' then
            if not it.jobs[mjob] then return false end
        end
    end
    return true
end

local item_meta_cache = {}
local function get_item_meta(item_id, it)
    local cached = item_meta_cache[item_id]
    if cached then return cached end

    local desc = ''
    if res.item_descriptions and res.item_descriptions[item_id] and res.item_descriptions[item_id].en then
        desc = res.item_descriptions[item_id].en
    end

    local jobs_str = ''
    if it and it.jobs and type(it.jobs) == 'table' and res.jobs then
        local list = {}
        for jid, allowed in pairs(it.jobs) do
            if allowed and type(jid) == 'number' then
                local jr = res.jobs[jid]
                if jr and jr.ens and jr.ens ~= '' and jr.ens ~= 'NON' then
                    list[#list + 1] = jr.ens
                end
            end
        end
        if #list >= 20 then
            jobs_str = 'All Jobs'
        elseif #list > 0 then
            table.sort(list)
            jobs_str = table.concat(list, ' ')
        end
    end

    local flags = (it and type(it.flags) == 'table') and it.flags or nil
    cached = {
        desc         = desc,
        jobs_str     = jobs_str,
        level        = (it and it.level) or 0,
        item_level   = (it and it.item_level) or 0,
        damage       = (it and it.damage) or 0,
        delay        = (it and it.delay) or 0,
        max_charges  = (it and it.max_charges) or 0,
        cast_delay   = (it and it.cast_delay) or 0,
        recast_delay = (it and it.recast_delay) or 0,
        rare         = (flags and flags.Rare) and true or false,
        ex           = (flags and flags.Exclusive) and true or false,
    }
    item_meta_cache[item_id] = cached
    return cached
end

local function sync_equipment()
    if not windower.ffxi.get_items then return end
    local player = windower.ffxi.get_player()
    local all = windower.ffxi.get_items()
    if not player or not all then return end

    local mjob = player.main_job_id
    local mlvl = player.main_job_level or 99
    local eq = all.equipment or {}
    local sig_parts = {}
    for slot_id = 0, 15 do
        local sn = EQUIP_SLOTS[slot_id + 1]
        sig_parts[slot_id + 1] = tostring(eq[sn .. '_bag'] or -1) .. ':' .. tostring(eq[sn] or 0)
    end
    last_equip_sig = table.concat(sig_parts, ',')
    local equipped = {}

    for slot_id = 0, 15 do
        local slot_name = EQUIP_SLOTS[slot_id + 1]
        local idx = eq[slot_name]
        local bag = eq[slot_name .. '_bag']
        if idx and idx > 0 and bag ~= nil then
            local entry = windower.ffxi.get_items(bag, idx)
            if type(entry) == 'table' and entry.id and entry.id > 0 then
                local it = res.items[entry.id]
                if it and it.en then
                    local aug_str, charges = decode_item_ext(entry)
                    local meta = get_item_meta(entry.id, it)
                    equipped[#equipped + 1] = {
                        id           = entry.id,
                        slot_id      = slot_id,
                        bag_id       = bag,
                        bag_index    = idx,
                        name         = it.en,
                        bag_short    = BAG_SHORT_BY_ID[bag] or ('B' .. tostring(bag)),
                        augments     = aug_str,
                        slot_mask    = compute_slot_mask(it),
                        usable       = (it.max_charges and it.max_charges > 0 and it.cast_time ~= nil) and true or false,
                        charges      = charges,
                        desc         = meta.desc,
                        jobs_str     = meta.jobs_str,
                        level        = meta.level,
                        item_level   = meta.item_level,
                        damage       = meta.damage,
                        delay        = meta.delay,
                        max_charges  = meta.max_charges,
                        cast_delay   = meta.cast_delay,
                        recast_delay = meta.recast_delay,
                        rare         = meta.rare,
                        ex           = meta.ex,
                    }
                end
            end
        end
    end

    local bags = {}
    for _, binfo in ipairs(EQUIP_BAGS) do
        local bag_tbl = windower.ffxi.get_items(binfo.id)
        if type(bag_tbl) == 'table' then
            for idx, entry in ipairs(bag_tbl) do
                if type(entry) == 'table' and entry.id and entry.id > 0 then
                    local it = res.items[entry.id]
                    if it and it.en and it.slots then
                        local mask = compute_slot_mask(it)
                        if mask > 0 and job_can_equip(it, mjob, mlvl) then
                            local aug_str, charges = decode_item_ext(entry)
                            local meta = get_item_meta(entry.id, it)
                            bags[#bags + 1] = {
                                id           = entry.id,
                                slot_id      = -1,
                                bag_id       = binfo.id,
                                bag_index    = idx,
                                name         = it.en,
                                bag_short    = binfo.short,
                                augments     = aug_str,
                                slot_mask    = mask,
                                usable       = (it.max_charges and it.max_charges > 0 and it.cast_time ~= nil) and true or false,
                                charges      = charges,
                                desc         = meta.desc,
                                jobs_str     = meta.jobs_str,
                                level        = meta.level,
                                item_level   = meta.item_level,
                                damage       = meta.damage,
                                delay        = meta.delay,
                                max_charges  = meta.max_charges,
                                cast_delay   = meta.cast_delay,
                                recast_delay = meta.recast_delay,
                                rare         = meta.rare,
                                ex           = meta.ex,
                            }
                        end
                    end
                end
            end
        end
    end

    table.sort(bags, function(a, b)
        if a.name ~= b.name then return a.name < b.name end
        return a.bag_id < b.bag_id
    end)

    quetz.call('set_equipment', { equipped = equipped, bags = bags })
end

local function sync_gs_sets()
    local player = windower.ffxi.get_player()
    if not player then return end
    local ok, catalog = pcall(gs_architect.build_catalog, player, res, decode_item_ext)
    if ok and catalog then
        quetz.call('set_gs_sets', catalog)
    end
end

local function sync_gs_commands()
    local player = windower.ffxi.get_player()
    if not player then return end
    local ok, catalog = pcall(gs_architect.build_commands, player)
    if ok and catalog then
        catalog.active_mode = gs_active_mode
        quetz.call('set_gs_commands', catalog)
    end
end

local function sync_map_state(me)
    local info = windower.ffxi.get_info and windower.ffxi.get_info()
    local zone_id = (info and info.zone) or 0
    local zone_name = (res.zones and res.zones[zone_id] and res.zones[zone_id].en) or ''
    local pos_text = (windower.ffxi.get_position and windower.ffxi.get_position()) or ''
    if not me then
        me = windower.ffxi.get_mob_by_target and windower.ffxi.get_mob_by_target('me')
    end
    local px = (me and me.x) or 0
    local py = (me and me.y) or 0
    local pz = (me and me.z) or 0
    local heading = (me and me.facing) or 0

    local ref_u, ref_v = 0.5, 0.5
    local has_ref = false
    local col_ch, row_str = pos_text:match('%(([A-P])%-(%d+)%)')
    if col_ch and row_str then
        local gc = col_ch:byte() - string.byte('A')
        local gr = tonumber(row_str) - 1
        if gc >= 0 and gc <= 14 and gr >= 0 and gr <= 14 then
            ref_u = (gc + 0.5) / 15.0
            ref_v = (gr + 0.5) / 15.0
            has_ref = true
        end
    end

    local map_id = 0
    local raw_mx, raw_my = 0, 0
    local has_coords = false
    if windower.ffxi.get_map_data then
        local ok, m1, m2, m3 = pcall(windower.ffxi.get_map_data)
        if not ok or m1 == nil then
            ok, m1, m2, m3 = pcall(windower.ffxi.get_map_data, px, py, pz)
        end
        if ok and type(m1) == 'number' then
            map_id = m1
        end
        if ok and type(m2) == 'number' and type(m3) == 'number' then
            raw_mx, raw_my = m2, m3
            has_coords = true
        end
    end

    -- Exact world->UV projection is performed natively in C++ from data/map.ini.
    -- Keep simple (A-O/1-15) grid cell fallback for any uncalibrated zone.
    local player_u, player_v = ref_u, ref_v
    local uv_x, uv_y = 1.0 / 640.0, -1.0 / 640.0

    quetz.call('set_map_state', {
        zone_id        = zone_id,
        map_id         = map_id,
        zone_name      = zone_name,
        pos_text       = pos_text,
        player_u       = math.max(0.0, math.min(1.0, player_u)),
        player_v       = math.max(0.0, math.min(1.0, player_v)),
        heading        = heading,
        uv_per_yalm_x  = uv_x,
        uv_per_yalm_y  = uv_y,
        has_map_coords = has_coords,
        raw_mx         = raw_mx,
        raw_my         = raw_my,
    })
end

local function sync_mounts()
    if not windower.ffxi.get_key_items or not res.mounts then return end
    local kis = windower.ffxi.get_key_items() or {}
    local seen = {}
    local out = {}
    for _, ki_id in ipairs(kis) do
        if type(ki_id) == 'number' and ki_id >= 3072 then
            local mid = ki_id - 3072
            local m = res.mounts[mid]
            if m and m.en and m.en ~= '' and not seen[mid] then
                seen[mid] = true
                out[#out + 1] = {
                    id   = mid,
                    name = m.en,
                    desc = m.endesc or '',
                }
            end
        end
    end
    table.sort(out, function(a, b) return a.name < b.name end)
    quetz.call('set_mounts', out)
end

local function equip_item_packet(slot_id, bag_id, item_idx)
    if not slot_id or slot_id < 0 or slot_id > 15 then return end
    local p = packets.new('outgoing', 0x050, {
        ['Item Index'] = item_idx or 0,
        ['Equip Slot'] = slot_id,
        ['Bag']        = bag_id or 0,
    })
    packets.inject(p)
    equip_dirty = true
    equip_sync_after = os.clock() + 0.5
end

local function save_gear_snapshot(set_name)
    local all = windower.ffxi.get_items and windower.ffxi.get_items()
    if not all or not all.equipment then return end
    local eq = all.equipment
    local label = (set_name and set_name ~= '') and set_name or ('saved_' .. os.date('%H%M%S'))
    local lines = { ('-- Saved %s\nsets.%s = {\n'):format(os.date('%Y-%m-%d %H:%M:%S'), label) }
    for slot_id = 0, 15 do
        local sname = EQUIP_SLOTS[slot_id + 1]
        local idx = eq[sname]
        local bag = eq[sname .. '_bag']
        if idx and idx > 0 and bag ~= nil then
            local entry = windower.ffxi.get_items(bag, idx)
            if type(entry) == 'table' and entry.id and entry.id > 0 then
                local it = res.items[entry.id]
                if it and it.en then
                    local aug_str = decode_item_ext(entry)
                    if aug_str ~= '' then
                        local aug_parts = {}
                        for part in aug_str:gmatch('[^,]+') do
                            local trimmed = part:match('^%s*(.-)%s*$')
                            if trimmed ~= '' then aug_parts[#aug_parts + 1] = ('"%s"'):format(lua_escape(trimmed)) end
                        end
                        lines[#lines + 1] = ('    %s = { name="%s", augments={ %s } },\n'):format(
                            sname, lua_escape(it.en), table.concat(aug_parts, ', '))
                    else
                        lines[#lines + 1] = ('    %s = "%s",\n'):format(sname, lua_escape(it.en))
                    end
                end
            end
        end
    end
    lines[#lines + 1] = '}\n\n'
    local f = io.open(saved_sets_file, 'a')
    if f then
        f:write(table.concat(lines))
        f:close()
        say(('Saved gear set "%s" to data/saved_sets.lua'):format(label))
    end
end

local function default_main_menu()
    return {
        { id = 'equip',     label = 'Equipment',             command = '',              visible = true },
        { id = 'macros',    label = 'Macros',                command = '',              visible = true },
        { id = 'quickbar',  label = 'Quick Bar [RB]',        command = '',              visible = true },
        { id = 'items',     label = 'Items',                 command = '',              visible = true },
        { id = 'magic',     label = 'Magic',                 command = '',              visible = true },
        { id = 'abilities', label = 'Abilities',             command = '',              visible = true },
        { id = 'status',    label = 'Status',                command = '',              visible = true },
        { id = 'trusts',    label = 'Trusts',                command = '',              visible = true },
        { id = 'heal',      label = 'Heal / Rest',           command = 'input /heal',   visible = true },
        { id = 'mount',     label = 'Mount / Dismount',      command = 'quetz mount',   visible = true },
        { id = 'map',       label = 'Map',                   command = '',              visible = true },
        { id = 'gearswap',  label = 'GearSwap',              command = '',              visible = true },
        { id = 'settings',  label = 'QuetzUI Settings [F9]', command = '',              visible = true },
        { id = 'native_ui', label = 'Toggle Native UI [F10]',command = '',              visible = true },
    }
end

local function save_main_menu()
    local f = io.open(menu_file, 'w')
    if not f then return false end
    f:write('return {\n')
    for _, it in ipairs(main_menu_items) do
        f:write(('    { id = "%s", label = "%s", command = "%s", visible = %s },\n'):format(
            lua_escape(it.id), lua_escape(it.label), lua_escape(it.command or ''),
            it.visible == false and 'false' or 'true'))
    end
    f:write('}\n')
    f:close()
    return true
end

local function load_main_menu()
    local f = io.open(menu_file, 'r')
    if f then
        f:close()
        local ok, loaded = pcall(dofile, menu_file)
        if ok and type(loaded) == 'table' and #loaded > 0 then
            main_menu_items = loaded
            local migrated = false
            local has_map = false
            local has_qb = false
            local macros_idx = nil
            local gs_idx = nil
            for i, it in ipairs(main_menu_items) do
                if it.id == 'party' and it.label == 'Party / Trusts' then
                    it.id = 'trusts'
                    it.label = 'Trusts'
                    migrated = true
                elseif it.id == 'gs_reload' then
                    it.id = 'gearswap'
                    it.label = 'GearSwap'
                    it.command = ''
                    migrated = true
                end
                if it.id == 'map' then has_map = true end
                if it.id == 'quickbar' then has_qb = true end
                if it.id == 'macros' then macros_idx = i end
                if it.id == 'gearswap' then gs_idx = i end
            end
            if not has_qb then
                local qentry = { id = 'quickbar', label = 'Quick Bar [RB]', command = '', visible = true }
                if macros_idx then
                    table.insert(main_menu_items, macros_idx + 1, qentry)
                else
                    main_menu_items[#main_menu_items + 1] = qentry
                end
                migrated = true
            end
            if not has_map then
                local entry = { id = 'map', label = 'Map', command = '', visible = true }
                if gs_idx then
                    table.insert(main_menu_items, gs_idx, entry)
                else
                    main_menu_items[#main_menu_items + 1] = entry
                end
                migrated = true
            end
            if migrated then save_main_menu() end
        else
            main_menu_items = default_main_menu()
            save_main_menu()
        end
    else
        main_menu_items = default_main_menu()
        save_main_menu()
    end
    quetz.call('set_main_menu', main_menu_items)
end

local function handle_menu_op(op, args)
    op = op and op:lower() or ''
    if op == 'toggle' then
        local idx = tonumber(args[2])
        if idx and main_menu_items[idx] then
            main_menu_items[idx].visible = not (main_menu_items[idx].visible ~= false)
            save_main_menu()
            quetz.call('set_main_menu', main_menu_items)
        end
    elseif op == 'move' then
        local idx = tonumber(args[2])
        local dir = tonumber(args[3]) or 0
        if idx and main_menu_items[idx] then
            local dst = idx + dir
            if dst >= 1 and dst <= #main_menu_items then
                main_menu_items[idx], main_menu_items[dst] = main_menu_items[dst], main_menu_items[idx]
                save_main_menu()
                quetz.call('set_main_menu', main_menu_items)
            end
        end
    elseif op == 'del' then
        local idx = tonumber(args[2])
        if idx and main_menu_items[idx] and tostring(main_menu_items[idx].id):sub(1, 7) == 'custom_' then
            table.remove(main_menu_items, idx)
            save_main_menu()
            quetz.call('set_main_menu', main_menu_items)
        end
    elseif op == 'add' then
        local raw = table.concat(args, ' ', 2)
        local lbl, cmd = raw:match('^"(.-)"%s+"(.-)"$')
        if lbl and cmd and lbl ~= '' and cmd ~= '' then
            main_menu_items[#main_menu_items + 1] = {
                id      = 'custom_' .. tostring(os.time()) .. '_' .. tostring(#main_menu_items + 1),
                label   = lbl,
                command = cmd,
                visible = true,
            }
            save_main_menu()
            quetz.call('set_main_menu', main_menu_items)
        end
    elseif op == 'reset' then
        main_menu_items = default_main_menu()
        save_main_menu()
        quetz.call('set_main_menu', main_menu_items)
    end
end

local function set_custom_slot(raw_args)
    local set_num = tonumber(raw_args[1])
    local pal = raw_args[2] and raw_args[2]:lower() or ''
    local slot_num = tonumber(raw_args[3])
    if not set_num or set_num < 1 or set_num > NUM_SETS or (pal ~= 'ctrl' and pal ~= 'alt') or not slot_num or slot_num < 1 or slot_num > NUM_SLOTS then
        say('Usage: //quetz setslot <set 1-10> <ctrl|alt> <slot 1-10> "<label>" "<command>"')
        return
    end
    local rest = table.concat(raw_args, ' ', 4)
    local lbl, cmd = rest:match('^"(.-)"%s+"(.-)"$')
    if not lbl or not cmd then
        say('Usage: //quetz setslot <set 1-10> <ctrl|alt> <slot 1-10> "<label>" "<command>"')
        return
    end
    book.sets[set_num][pal][slot_num] = {
        kind    = 'cmd',
        name    = lbl,
        label   = lbl,
        command = cmd,
        tooltip = lbl,
        target  = '',
        recast  = '',
    }
    save_bars()
    quetz.set_macro_book(book)
    say(('Updated Set %d %s slot %d -> [%s]'):format(set_num, pal:upper(), slot_num, lbl))
end

local function mount_or_dismount()
    local player = windower.ffxi.get_player()
    if player and player.status == 85 then
        windower.send_command('input /dismount')
        return
    end
    sync_mounts()
    quetz.call('open_main_panel', 'mount')
end

local function sync_quickbar()
    if not native_ready then return end
    local snap = quick_engine.build_snapshot()
    if snap then
        quetz.call('set_quickbar_state', snap)
    end
end

local function full_resync()
    load_bars()
    load_main_menu()
    bootstrap_buff_packets()
    quetz.set_action_catalog(macro_gen.build_catalog())
    sync_learned_actions()
    sync_usable_items()
    sync_equipment()
    sync_gs_sets()
    sync_gs_commands()
    quetz.call('set_gs_weapons_locked', gs_weapons_locked)
    sync_mounts()
    sync_buffs()
    sync_recasts()
    sync_player_state()
    sync_entities()
    sync_map_state()
    quick_engine.init({
        addon_path    = addon_path,
        res           = res,
        say           = say,
        get_target_id = function() return last_target_id end,
    })
    sync_quickbar()
end

local function toggle_lock_target(tid)
    local player = windower.ffxi.get_player()
    if not player then return end
    if player.target_locked then
        windower.send_command('input /lockon')
        return
    end
    local cur = windower.ffxi.get_mob_by_target and windower.ffxi.get_mob_by_target('t') or nil
    if cur and (not tid or tid == 0 or cur.id == tid) then
        windower.send_command('input /lockon')
        return
    end
    if tid and tid ~= 0 then
        local mob = windower.ffxi.get_mob_by_id(tid)
        if mob and mob.valid_target then
            local p = packets.new('incoming', 0x058, {
                ['Player']       = player.id,
                ['Target']       = mob.id,
                ['Player Index'] = player.index,
            })
            packets.inject(p)
        end
    end
end

local function set_autorun(on)
    if not (windower.ffxi and windower.ffxi.run) then return end
    if on then
        local me = windower.ffxi.get_mob_by_target and windower.ffxi.get_mob_by_target('me') or nil
        autorun_angle = (me and type(me.facing) == 'number') and me.facing or nil
        autorun_enabled = true
        if autorun_angle then
            windower.ffxi.run(autorun_angle)
        else
            windower.ffxi.run(true)
        end
    else
        autorun_enabled = false
        autorun_angle = nil
        windower.ffxi.run(false)
    end
end

local function unlock_camera()
    local player = windower.ffxi.get_player()
    if player and player.target_locked then
        windower.send_command('input /lockon')
    end
end

local function engage_mob_by_id(mob_id)
    local player = windower.ffxi.get_player()
    if not player or not mob_id or mob_id == 0 then return end
    local mob = windower.ffxi.get_mob_by_id(mob_id)
    if not mob or not mob.valid_target then
        say('Cannot engage: invalid target')
        return
    end
    if mob.distance > 30.5 * 30.5 then
        say(('Too far from %s (%.1fy - move within 30y)'):format(mob.name, math.sqrt(mob.distance)))
        return
    end
    local cat = (player.status == 1) and 0x0F or 0x02
    local p = packets.new('outgoing', 0x01A, {
        ['Target']       = mob.id,
        ['Target Index'] = mob.index,
        ['Category']     = cat,
        ['Param']        = 0,
        ['X Offset']     = 0,
        ['Z Offset']     = 0,
        ['Y Offset']     = 0,
    })
    packets.inject(p)
end

local function check_mob_by_id(mob_id)
    if not mob_id or mob_id == 0 then return end
    local mob = windower.ffxi.get_mob_by_id(mob_id)
    if not mob or not mob.valid_target then
        say('Cannot check: invalid target')
        return
    end
    local p = packets.new('outgoing', 0x0DD, {
        ['Target']       = mob.id,
        ['Target Index'] = mob.index,
        ['_unknown1']    = 0,
        ['Check Type']   = 0,
    })
    packets.inject(p)
end

local function interact_npc_by_id(mob_id)
    if not mob_id or mob_id == 0 then return end
    local mob = windower.ffxi.get_mob_by_id(mob_id)
    if not mob or not mob.valid_target or not mob.is_npc then
        say('Cannot interact: invalid NPC target')
        return
    end
    -- Standard FFXI NPC talk range check (6.0 yalms + small slack)
    if mob.distance > 6.2 * 6.2 then
        say(('Too far from %s (%.1fy - move within 6y)'):format(mob.name, math.sqrt(mob.distance)))
        return
    end
    local p = packets.new('outgoing', 0x01A, {
        ['Target']       = mob.id,
        ['Target Index'] = mob.index,
        ['Category']     = 0,
        ['Param']        = 0,
        ['X Offset']     = 0,
        ['Z Offset']     = 0,
        ['Y Offset']     = 0,
    })
    packets.inject(p)
end

local function parse_action_args(args, start_idx)
    if #args < start_idx + 1 then return nil, nil, nil end
    local kind = args[start_idx]
    local rest = table.concat(args, ' ', start_idx + 1)
    local qname, qtarget = rest:match('^"(.-)"%s*(.*)$')
    if qname then return kind, qname, (qtarget ~= '' and qtarget or nil) end
    local name_part, last_tok = rest:match('^(.-)%s+(<[^>]+>)$')
    if name_part and last_tok then return kind, name_part, last_tok end
    return kind, rest, nil
end

local function assign_slot(set_num, pal, slot_num, kind, name, target)
    set_num = tonumber(set_num)
    slot_num = tonumber(slot_num)
    pal = pal and pal:lower() or ''
    if pal ~= 'ctrl' and pal ~= 'alt' then return false, 'Palette must be ctrl or alt' end
    if not set_num or set_num < 1 or set_num > NUM_SETS then return false, 'Set must be 1..10' end
    if not slot_num or slot_num < 1 or slot_num > NUM_SLOTS then return false, 'Slot must be 1..10' end
    local slot_data, err = macro_gen.build_macro(kind, name, target)
    if not slot_data then return false, err end
    book.sets[set_num][pal][slot_num] = slot_data
    save_bars()
    quetz.set_macro_book(book)
    local key_lbl = (slot_num == 10) and '0' or tostring(slot_num)
    say(('Assigned Set %d %s+%s -> [%s] %s'):format(set_num, pal:upper(), key_lbl, slot_data.label, slot_data.command))
    return true
end

windower.register_event('load', function()
    local ok, info = quetz.init(windower.addon_path)
    if ok then
        native_ready = true
        windower.send_command('keyboard_blockinput 0')
        say('Loaded: ' .. tostring(info))
        say('F10=QuetzMode | F9=Diag | F8=Pin Bar | F7=Targets | F6=Party | Tab/LB/RB=Target | Enter/Confirm=Actions')
        full_resync()
    else
        say('ERROR initializing native module: ' .. tostring(info))
    end
end)

windower.register_event('unload', function()
    set_autorun(false)
    set_game_kbd_blocked(false)
    windower.send_command('keyboard_blockinput 0')
    if native_ready then
        quetz.shutdown()
        native_ready = false
    end
end)

windower.register_event('login', function()
    if native_ready then sync_learned_actions() end
end)

windower.register_event('job change', function()
    if native_ready then
        gs_active_mode = ''
        gs_weapons_locked = false
        quetz.call('set_gs_weapons_locked', false)
        sync_learned_actions()
        sync_equipment()
        sync_gs_sets()
        sync_gs_commands()
    end
end)

windower.register_event('level up', function()
    if native_ready then sync_learned_actions() end
end)

windower.register_event('add item', function()
    if native_ready then items_dirty = true end
end)

windower.register_event('remove item', function()
    if native_ready then items_dirty = true end
end)

windower.register_event('zone change', function()
    if native_ready then
        set_autorun(false)
        items_dirty = true
        buff_timers = nil
        recast_peaks = {}
        map_cal.valid = false
        quick_engine.on_zone_change()
    end
end)

windower.register_event('gain buff', function(buff_id)
    if native_ready then
        sync_buffs()
        local b = res.buffs and res.buffs[buff_id]
        if b and b.en then quick_engine.on_buff_change(true, b.en) end
    end
end)

windower.register_event('lose buff', function(buff_id)
    if native_ready then
        sync_buffs()
        local b = res.buffs and res.buffs[buff_id]
        if b and b.en then quick_engine.on_buff_change(false, b.en) end
    end
end)

windower.register_event('incoming text', function(original)
    if not native_ready or not original then return end
    local job, stance, tier = original:match('(%u%u%u):%s*([A-Z]+)%s*|%s*([A-Z]+)')
    if job and stance and tier then
        gs_active_mode = stance .. ' | ' .. tier
        quetz.call('set_gs_active_mode', gs_active_mode)
    end
    if original:find('All slots enabled', 1, true) then
        gs_weapons_locked = false
        quetz.call('set_gs_weapons_locked', false)
    elseif original:find('All slots disabled', 1, true) then
        gs_weapons_locked = true
        quetz.call('set_gs_weapons_locked', true)
    end
end)

windower.register_event('incoming chunk', function(id, data)
    if not native_ready then return end
    if id == 0x037 then
        parse_0x037(data)
    elseif id == 0x063 then
        if parse_0x063(data) then
            sync_buffs()
        end
    elseif id == 0x050 or id == 0x01D then
        equip_dirty = true
        equip_sync_after = os.clock() + 0.05
        items_dirty = true
    end
end)

windower.register_event('action', function(act)
    if not native_ready or not act then return end
    quick_engine.on_action(act)
    local player = windower.ffxi.get_player()
    if not player then return end

    local cat = act.category or 0
    -- Ignore basic melee (1), ranged finish (2), and ranged start (12).
    if cat == 1 or cat == 2 or cat == 12 then return end

    local actor_id = act.actor_id or 0
    local is_me = (actor_id == player.id)
    local t1 = act.targets and act.targets[1]
    local first_act = t1 and t1.actions and t1.actions[1]
    local tgt_mob = (t1 and t1.id) and windower.ffxi.get_mob_by_id(t1.id) or nil
    local tgt_name = (tgt_mob and tgt_mob.name) or ''
    if tgt_mob and tgt_mob.id == actor_id then tgt_name = '' end

    -- 1. Player Casting Time Bar (Spells Cat 8/4, Items Cat 9/5)
    if is_me then
        local p = act.param or 0
        local aid = (first_act and first_act.param) or 0
        if cat == 8 then
            if p == 24931 then
                local sp = res.spells and res.spells[aid]
                quetz.call('set_cast_state', {
                    state    = 1,
                    name     = (sp and sp.en) or 'Casting...',
                    target   = tgt_name,
                    duration = (sp and sp.cast_time) or 3.0,
                })
            elseif p == 28787 then
                quetz.call('set_cast_state', { state = 3, name = '', target = '', duration = 0 })
            end
        elseif cat == 4 then
            local sp = res.spells and res.spells[p]
            quetz.call('set_cast_state', { state = 2, name = (sp and sp.en) or '', target = tgt_name, duration = 0 })
        elseif cat == 9 then
            if p == 24931 then
                local it = res.items and res.items[aid]
                quetz.call('set_cast_state', {
                    state    = 1,
                    name     = (it and it.en) or 'Using item...',
                    target   = tgt_name,
                    duration = (it and it.cast_time) or 1.5,
                })
            elseif p == 28787 then
                quetz.call('set_cast_state', { state = 3, name = '', target = '', duration = 0 })
            end
        elseif cat == 5 then
            local it = res.items and res.items[p]
            quetz.call('set_cast_state', { state = 2, name = (it and it.en) or '', target = tgt_name, duration = 0 })
        end
    end

    -- 2. Focused Special-Ability Battle Log (Party/Alliance + Nearby/Engaged Enemies)
    local party_ids = get_party_id_set()
    local is_party = party_ids[actor_id] == true
    local actor_mob = windower.ffxi.get_mob_by_id(actor_id)
    local is_enemy = (not is_party) and actor_mob and actor_mob.is_npc == true and actor_mob.spawn_type == 16
    if not is_party then
        if not is_enemy then return end
        local near = actor_mob.distance and actor_mob.distance <= (35 * 35)
        local hits_party = false
        if act.targets then
            for _, t in ipairs(act.targets) do
                if t.id and party_ids[t.id] then hits_party = true; break end
            end
        end
        if not near and not hits_party then return end
    end

    local actor_name = (actor_mob and actor_mob.name) or (is_me and player.name) or 'Unknown'
    local p = act.param or 0
    local aid = (first_act and first_act.param) or 0
    local phase, action_name, effect = nil, nil, ''

    if cat == 7 then -- WS / Monster TP move readying or interrupted
        if p == 24931 then phase = 0
        elseif p == 28787 then phase = 2 end
        local tbl = is_enemy and res.monster_abilities or res.weapon_skills
        local entry = tbl and tbl[aid]
        action_name = (entry and entry.en) or (is_enemy and 'Special Move' or 'Weapon Skill')
    elseif cat == 8 then -- Spell casting or interrupted
        if p == 24931 then phase = 0
        elseif p == 28787 then phase = 2 end
        local sp = res.spells and res.spells[aid]
        action_name = (sp and sp.en) or 'Spell'
    elseif cat == 9 and is_party then -- Item use start or interrupted
        if p == 24931 then phase = 0
        elseif p == 28787 then phase = 2 end
        local it = res.items and res.items[aid]
        action_name = (it and it.en) or 'Item'
    elseif cat == 3 then -- WS finish
        phase = 1
        local ws = res.weapon_skills and res.weapon_skills[p]
        action_name = (ws and ws.en) or 'Weapon Skill'
        effect = summarize_action_effect(act, party_ids)
    elseif cat == 4 then -- Spell finish
        phase = 1
        local sp = res.spells and res.spells[p]
        action_name = (sp and sp.en) or 'Spell'
        effect = summarize_action_effect(act, party_ids)
    elseif cat == 5 and is_party then -- Item finish
        phase = 1
        local it = res.items and res.items[p]
        action_name = (it and it.en) or 'Item'
        effect = summarize_action_effect(act, party_ids)
    elseif cat == 6 or cat == 14 or cat == 15 then -- Job Ability
        phase = 1
        local ja = res.job_abilities and res.job_abilities[p]
        action_name = (ja and ja.en) or 'Job Ability'
        effect = summarize_action_effect(act, party_ids)
    elseif cat == 11 then -- Monster TP move finish
        phase = 1
        local ma = res.monster_abilities and res.monster_abilities[p]
        action_name = (ma and ma.en) or 'Special Move'
        effect = summarize_action_effect(act, party_ids)
    elseif cat == 13 then -- Pet / Avatar ability finish
        phase = 1
        local ja = res.job_abilities and res.job_abilities[p]
        local ma = res.monster_abilities and res.monster_abilities[p]
        action_name = (ja and ja.en) or (ma and ma.en) or 'Pet Ability'
        effect = summarize_action_effect(act, party_ids)
    end

    if phase ~= nil and action_name then
        quetz.call('push_battle_event', {
            actor_id = actor_id,
            actor    = actor_name,
            is_enemy = is_enemy and true or false,
            action   = action_name,
            target   = tgt_name,
            effect   = effect or '',
            phase    = phase,
        })
    end
end)

windower.register_event('prerender', function()
    if not native_ready then return end

    if quetz.consume_resync() then
        set_game_kbd_blocked(false)
        full_resync()
        say('UI payload hot-reloaded & state resynced!')
    end

    local cmds = quetz.poll_commands()
    if cmds then
        for _, cmd in ipairs(cmds) do
            if cmd and cmd ~= '' then
                if cmd:lower() == 'gs reload' then
                    gs_weapons_locked = false
                    quetz.call('set_gs_weapons_locked', false)
                end
                windower.send_command(cmd)
            end
        end
    end

    local typing = quetz.call('is_text_input_active') and true or false
    set_game_kbd_blocked(typing)

    if autorun_enabled and windower.ffxi and windower.ffxi.run then
        local pl = windower.ffxi.get_player()
        if pl and pl.status == 4 then
            set_autorun(false)
        elseif autorun_angle then
            windower.ffxi.run(autorun_angle)
        else
            windower.ffxi.run(true)
        end
    end

    local now = os.clock()
    if now - last_player_sync >= 0.1 then
        last_player_sync = now
        sync_player_state()
    end
    if now - last_entity_sync >= 0.02 then
        last_entity_sync = now
        sync_entities()
    end
    if items_dirty and (now - last_items_sync >= 0.4) then
        items_dirty = false
        last_items_sync = now
        sync_usable_items()
    end
    if now - last_buff_sync >= 0.25 then
        last_buff_sync = now
        sync_buffs()
    end
    if now - last_recast_sync >= 0.2 then
        last_recast_sync = now
        sync_recasts()
    end
    if now - last_map_sync >= 0.08 then
        last_map_sync = now
        sync_map_state()
    end
    if now - last_qb_sync >= 0.15 then
        last_qb_sync = now
        sync_quickbar()
    end
    if equip_dirty and now >= equip_sync_after then
        equip_dirty = false
        last_equip_poll = now
        sync_equipment()
    elseif now - last_equip_poll >= 0.4 and quetz.call('is_main_menu_open') then
        last_equip_poll = now
        local all = windower.ffxi.get_items and windower.ffxi.get_items()
        local eq = all and all.equipment
        if eq then
            local sig_parts = {}
            for slot_id = 0, 15 do
                local sn = EQUIP_SLOTS[slot_id + 1]
                sig_parts[slot_id + 1] = tostring(eq[sn .. '_bag'] or -1) .. ':' .. tostring(eq[sn] or 0)
            end
            local sig = table.concat(sig_parts, ',')
            if sig ~= last_equip_sig then
                last_equip_sig = sig
                sync_equipment()
            end
        end
    end
end)

windower.register_event('mouse', function()
    if native_ready and quetz.want_capture_mouse() then return true end
end)

windower.register_event('keyboard', function(dik, pressed)
    if not native_ready then return end

    if dik == DIK_F10 and pressed then
        local on = quetz.toggle_quetz_mode()
        say('QuetzUI Mode: ' .. (on and 'ON (native UI hidden, controller intercepted)' or 'OFF (standard UI & pass-through)'))
        return true
    end
    if quetz.call('is_text_input_active') then return true end
    if dik == DIK_F9 and pressed then
        quetz.toggle()
        return true
    end
    if dik == DIK_F8 and pressed then
        local pinned = quetz.toggle_bar()
        say('Macro Bar pinned: ' .. (pinned and 'ON' or 'OFF (auto-show on LT/RT/Ctrl/Alt)'))
        return true
    end
    if dik == DIK_F7 and pressed then
        local vis = quetz.toggle_target_list()
        say('Nearby Targets: ' .. (vis and 'shown' or 'hidden'))
        return true
    end
    if dik == DIK_F6 and pressed then
        local vis = quetz.call('toggle_party_list')
        say('Party List: ' .. (vis and 'shown' or 'hidden'))
        return true
    end
    if dik == DIK_F4 and pressed then
        local vis = quetz.call('toggle_minimap')
        say('Minimap: ' .. (vis and 'shown' or 'hidden'))
        return true
    end
    if (dik == DIK_F5 or dik == DIK_SUBTRACT) and pressed then
        quetz.call('toggle_main_menu')
        return true
    end

    if quetz.is_quetz_mode() and not quetz.want_capture_keyboard() then
        local ctrl, alt, shift = quetz.get_modifiers()

        if dik == DIK_MINUS and not ctrl and not alt then
            if pressed then quetz.call('toggle_main_menu') end
            return true
        end
        if dik == DIK_TAB then
            if pressed then quetz.cycle_target(shift and -1 or 1) end
            return true
        end
        if quetz.call('is_main_menu_open') then
            if dik == DIK_ESC then
                if pressed then quetz.call('close_main_menu') end
                return true
            end
            if dik == 200 or dik == 208 or dik == 203 or dik == 205 or dik == 201 or dik == 209 then
                return true
            end
        end
        if quetz.is_target_menu_open() then
            if dik == 200 or dik == 208 or dik == 203 or dik == 205 or dik == 201 or dik == 209 or dik == DIK_ENTER then
                return true
            end
        end
        if dik == DIK_ENTER and not ctrl and not alt and quetz.has_target() and not quetz.is_target_menu_open() then
            if pressed then quetz.open_target_menu() end
            return true
        end
        if dik == DIK_ESC then
            if quetz.is_target_menu_open() then
                if pressed then quetz.close_target_menu() end
                return true
            elseif quetz.has_target() then
                if pressed then quetz.clear_target() end
                return true
            end
        end

        if ctrl or alt then
            local pal = (ctrl and not alt) and 'ctrl' or (alt and not ctrl and 'alt' or nil)
            if pal then
                local slot = DIK_TO_SLOT[dik]
                if slot then
                    if pressed then quetz.fire_macro_slot(pal, slot) end
                    return true
                end
                if dik == DIK_UP then
                    if pressed then quetz.cycle_set(-1) end
                    return true
                end
                if dik == DIK_DOWN then
                    if pressed then quetz.cycle_set(1) end
                    return true
                end
            end
        end
    end

    if quetz.want_capture_keyboard() then return true end
end)

windower.register_event('addon command', function(cmd, ...)
    cmd = cmd and cmd:lower() or 'toggle'
    local args = { ... }

    if not native_ready then
        say('Native module not initialized; check data/quetzui.log')
        return
    end

    if cmd == 'hotreload' or cmd == 'hr' then
        quetz.hotreload()
        say('Hot-reloading _QuetzUI_ui.dll...')

    elseif cmd == '_resync' then
        full_resync()

    elseif cmd == 'refreshactions' then
        sync_learned_actions()
        sync_usable_items()
        say('Refreshed learned spells, abilities, WS, items, and trusts')

    elseif cmd == 'toggle' then
        local vis = quetz.toggle()
        say('Diagnostics window: ' .. (vis and 'shown' or 'hidden'))

    elseif cmd == 'bar' then
        local pinned = quetz.toggle_bar()
        say('Macro Bar pinned: ' .. (pinned and 'ON' or 'OFF (auto-show on LT/RT/Ctrl/Alt)'))

    elseif cmd == 'targets' then
        local vis = quetz.toggle_target_list()
        say('Nearby Targets: ' .. (vis and 'shown' or 'hidden'))

    elseif cmd == 'party' then
        local vis = quetz.call('toggle_party_list')
        say('Party List: ' .. (vis and 'shown' or 'hidden'))

    elseif cmd == 'menu' then
        if args[1] and args[1] ~= '' then
            quetz.call('open_main_panel', args[1]:lower())
        else
            quetz.call('toggle_main_menu')
        end

    elseif cmd == 'equip' then
        if #args >= 3 then
            equip_item_packet(tonumber(args[1]), tonumber(args[2]), tonumber(args[3]))
        else
            quetz.call('open_main_panel', 'equip')
        end

    elseif cmd == 'refreshequip' then
        sync_equipment()
        sync_gs_sets()

    elseif cmd == 'refreshmounts' then
        sync_mounts()

    elseif cmd == 'gsexport' then
        local entry_id = table.concat(args, ' ')
        local ok, msg, is_live = gs_architect.export_all_to_entry(windower.ffxi.get_player(), entry_id, res, decode_item_ext)
        say(msg)
        if ok then
            sync_gs_sets()
            if is_live then windower.send_command('gs reload') end
        end

    elseif cmd == 'gsexportslot' then
        local slot_id = tonumber(args[1])
        local entry_id = table.concat(args, ' ', 2)
        local ok, msg, is_live = gs_architect.export_slot_to_entry(windower.ffxi.get_player(), entry_id, slot_id, res, decode_item_ext)
        say(msg)
        if ok then
            sync_gs_sets()
            if is_live then windower.send_command('gs reload') end
        end

    elseif cmd == 'gsequip' then
        local entry_id = table.concat(args, ' ')
        local ok, msg = gs_architect.equip_entry(windower.ffxi.get_player(), entry_id, res, decode_item_ext, equip_item_packet)
        say(msg)
        if ok then equip_dirty = true end

    elseif cmd == 'gsclear' then
        local entry_id = table.concat(args, ' ')
        local ok, msg, is_live = gs_architect.clear_entry(windower.ffxi.get_player(), entry_id)
        say(msg)
        if ok then
            sync_gs_sets()
            if is_live then windower.send_command('gs reload') end
        end

    elseif cmd == 'partyfont' then
        local idx = tonumber(args[1])
        if not idx or idx < 1 or idx > 5 then
            say('Usage: //quetz partyfont <1-5>')
            return
        end
        quetz.call('set_party_font', idx)
        say('Party font set to #' .. tostring(idx))

    elseif cmd == 'minimap' then
        local vis = quetz.call('toggle_minimap')
        say('Minimap: ' .. (vis and 'shown' or 'hidden'))

    elseif cmd == 'map' then
        quetz.call('open_main_panel', 'map')

    elseif cmd == 'gearswap' or cmd == 'gs' then
        quetz.call('open_main_panel', 'gearswap')

    elseif cmd == 'refreshgs' then
        sync_gs_commands()
        say('Refreshed GearSwap commands')

    elseif cmd == 'weaponlock' or cmd == 'lockweapons' or cmd == 'wlock' then
        toggle_gs_weapons_locked(args[1])

    elseif cmd == 'macros' then
        quetz.call('open_main_panel', 'macros')

    elseif cmd == 'quickbar' then
        quetz.call('open_main_panel', 'quickbar')

    elseif cmd == 'qb' then
        quick_engine.handle_command(args)
        sync_quickbar()

    elseif cmd == 'togglelock' then
        toggle_lock_target(tonumber(args[1]))

    elseif cmd == 'autorun' then
        local a = args[1] and args[1]:lower() or 'off'
        set_autorun(a == 'on' or a == '1' or a == 'true')

    elseif cmd == 'marktarget' then
        local tid = last_target_id
        local mob = (tid and tid ~= 0) and windower.ffxi.get_mob_by_id(tid) or nil
        if not mob then
            mob = windower.ffxi.get_mob_by_target and windower.ffxi.get_mob_by_target('t') or nil
        end
        if mob and mob.id and mob.id ~= 0 then
            quick_engine.mark_target(mob.id, mob.name or 'Target')
            quetz.call('set_marked_target', mob.id)
            say('Marked: ' .. (mob.name or 'Target'))
            sync_quickbar()
        else
            say('No target to mark')
        end

    elseif cmd == 'clearmark' then
        quick_engine.clear_mark()
        quetz.call('set_marked_target', 0)
        say('Cleared mark')
        sync_quickbar()

    elseif cmd == 'setslot' then
        set_custom_slot(args)

    elseif cmd == 'saveset' then
        save_gear_snapshot(args[1])

    elseif cmd == 'menuop' then
        handle_menu_op(args[1], args)

    elseif cmd == 'mount' then
        mount_or_dismount()

    elseif cmd == 'filter' then
        local name = args[1] and args[1]:lower() or 'all'
        quetz.set_target_filter(name)
        say('Target filter: ' .. name)

    elseif cmd == 'engage' then
        local tid = tonumber(args[1])
        if tid and tid > 0 then engage_mob_by_id(tid) end

    elseif cmd == 'check' then
        local tid = tonumber(args[1])
        if tid and tid > 0 then check_mob_by_id(tid) end

    elseif cmd == 'unlock' then
        unlock_camera()

    elseif cmd == 'loghold' then
        local sec = tonumber(args[1])
        if not sec or sec < 0.5 or sec > 15 then
            say('Usage: //quetz loghold <0.5-15>')
            return
        end
        quetz.call('set_log_hold', sec)
        say(('Battle Log hold time: %.1fs'):format(sec))

    elseif cmd == 'cleartarget' then
        unlock_camera()

    elseif cmd == 'interact' then
        local tid = tonumber(args[1])
        if tid and tid > 0 then interact_npc_by_id(tid) end

    elseif cmd == 'mode' or cmd == 'hideui' then
        local arg = args[1] and args[1]:lower() or 'toggle'
        local target
        if arg == 'on' or arg == 'true' or arg == '1' then target = true
        elseif arg == 'off' or arg == 'false' or arg == '0' then target = false
        else target = not quetz.is_quetz_mode() end
        quetz.set_quetz_mode(target)
        say('QuetzUI Mode: ' .. (target and 'ON (native UI hidden, controller intercepted)' or 'OFF (standard UI & pass-through)'))

    elseif cmd == 'set' then
        local s = tonumber(args[1])
        if not s or s < 1 or s > NUM_SETS then say('Usage: //quetz set <1-10>'); return end
        book.active_set = s
        quetz.set_active_set(s)
        say('Active macro set: ' .. s)

    elseif cmd == 'assign' then
        local set_num, pal, slot_num = args[1], args[2], args[3]
        local kind, name, target = parse_action_args(args, 4)
        if not set_num or not pal or not slot_num or not kind or not name then
            say('Usage: //quetz assign <set 1-10> <ctrl|alt> <slot 1-10> <spell|ja|ws> "<name>" [target]')
            return
        end
        local ok, err = assign_slot(set_num, pal, slot_num, kind, name, target)
        if not ok then say('Assign failed: ' .. tostring(err)) end

    elseif cmd == 'add' then
        local kind, name, target = parse_action_args(args, 1)
        if not kind or not name then say('Usage: //quetz add <spell|ja|ws> <name> [target]'); return end
        local set_num, pal, slot_num = quetz.get_selected_slot()
        local ok, err = assign_slot(set_num, pal, slot_num, kind, name, target)
        if not ok then say('Add failed: ' .. tostring(err)) end

    elseif cmd == 'clear' then
        local set_num = tonumber(args[1])
        local pal = args[2] and args[2]:lower() or ''
        local slot_num = tonumber(args[3])
        if not set_num or set_num < 1 or set_num > NUM_SETS or (pal ~= 'ctrl' and pal ~= 'alt') or not slot_num or slot_num < 1 or slot_num > NUM_SLOTS then
            say('Usage: //quetz clear <set 1-10> <ctrl|alt> <slot 1-10>')
            return
        end
        book.sets[set_num][pal][slot_num] = nil
        save_bars()
        quetz.set_macro_book(book)
        say(('Cleared Set %d %s slot %d'):format(set_num, pal:upper(), slot_num))

    elseif cmd == 'reloadbars' then
        load_bars()
        say(('Reloaded Macro Book %d: %s (Set %d)'):format(macro_library.active_book, book.name, book.active_set))

    elseif cmd == 'book' then
        switch_macro_book(table.concat(args, ' '))

    elseif cmd == 'renamebook' then
        rename_active_book(table.concat(args, ' '))

    elseif cmd == 'status' then
        local menu = quetz.get_active_menu() or '(none)'
        local mode = quetz.is_quetz_mode() and 'ON' or 'OFF'
        local set_num, pal, slot_num = quetz.get_selected_slot()
        say(('QuetzMode: %s | Native menu: %s | Book %d (%s) Set %d %s slot %d'):format(mode, menu, macro_library.active_book, book.name, set_num, pal:upper(), slot_num))

    else
        say('Commands: //quetz [menu|equip|macros|book|renamebook|weaponlock|hotreload|mode|bar|targets|party|filter|unlock|loghold|saveset|set|assign|add|setslot|clear|refreshactions|reloadbars|status|toggle]')
    end
end)
