-- QuetzUI smart macro generator
-- Derives default targeting tokens from Windower's res/*.lua bitmasks.

local res = require('resources')

local macro_gen = {}

-- Configurable default target tokens
macro_gen.defaults = {
    self_target     = '<me>',
    friendly_target = '<stpc>',
    enemy_target    = '<t>',
    corpse_target   = '<stpc>',
}

local function has_bit(mask, bit_val)
    if not mask then return false end
    return (math.floor(mask / bit_val) % 2) == 1
end

function macro_gen.default_target(targets_mask)
    if not targets_mask then
        return macro_gen.defaults.self_target
    end
    -- Windower's require('resources') converts .targets from a bitmask into a Set table
    if type(targets_mask) == 'table' then
        if targets_mask['Corpse'] then
            return macro_gen.defaults.corpse_target
        end
        if targets_mask['Party'] or targets_mask['Ally'] or targets_mask['Player'] then
            return macro_gen.defaults.friendly_target
        end
        if targets_mask['Enemy'] and not targets_mask['Self'] then
            return macro_gen.defaults.enemy_target
        end
        if targets_mask['Self'] and not targets_mask['Enemy'] then
            return macro_gen.defaults.self_target
        end
        if targets_mask['Enemy'] then
            return macro_gen.defaults.enemy_target
        end
        return macro_gen.defaults.self_target
    end
    if type(targets_mask) ~= 'number' or targets_mask == 0 then
        return macro_gen.defaults.self_target
    end
    -- Exact self-only
    if targets_mask == 1 then
        return macro_gen.defaults.self_target
    end
    -- Exact enemy-only
    if targets_mask == 32 then
        return macro_gen.defaults.enemy_target
    end
    -- Corpse (Raise/Reraise/etc.)
    if has_bit(targets_mask, 128) then
        return macro_gen.defaults.corpse_target
    end
    -- Friendly / Party / Alliance / Player bits (0x04=Party, 0x08=Ally, 0x10=Player)
    if has_bit(targets_mask, 4) or has_bit(targets_mask, 8) or has_bit(targets_mask, 16) then
        return macro_gen.defaults.friendly_target
    end
    -- Self + other fallback
    if has_bit(targets_mask, 1) and not has_bit(targets_mask, 32) then
        return macro_gen.defaults.self_target
    end
    return macro_gen.defaults.enemy_target
end

function macro_gen.make_short_label(name)
    if not name or name == '' then return '?' end
    if #name <= 10 then return name end
    -- Try abbreviating multi-word names slightly if long
    local trimmed = name:gsub(' ', '')
    if #trimmed <= 10 then return trimmed end
    return name:sub(1, 10)
end

local function normalize_kind(kind)
    if not kind then return nil end
    local k = kind:lower()
    if k == 'spell' or k == 'ma' or k == 'magic' then return 'spell' end
    if k == 'ja' or k == 'ability' or k == 'jobability' then return 'ja' end
    if k == 'ws' or k == 'weaponskill' then return 'ws' end
    if k == 'item' or k == 'it' or k == 'items' then return 'item' end
    return nil
end

local function get_table_for_kind(k)
    if k == 'spell' then return res.spells end
    if k == 'ja' then return res.job_abilities end
    if k == 'ws' then return res.weapon_skills end
    if k == 'item' then return res.items end
    return nil
end

local function find_entry(tbl, id_or_name)
    if not tbl or not id_or_name then return nil end
    if type(id_or_name) == 'number' then
        return tbl[id_or_name]
    end
    local needle = tostring(id_or_name):lower()
    local fallback = nil
    for _, v in pairs(tbl) do
        if v.en and v.en:lower() == needle then
            if tbl == res.items then
                if v.category == 'Usable' or (v.max_charges and v.max_charges > 0) then
                    return v
                end
                if not fallback then fallback = v end
            else
                return v
            end
        end
    end
    return fallback
end

function macro_gen.build_macro(kind, id_or_name, target_override)
    local raw_k = tostring(kind or ''):lower()
    if raw_k == 'mount' then
        local name = tostring(id_or_name or '')
        if name == '' then return nil, 'Missing mount name' end
        return {
            kind    = 'mount',
            name    = name,
            label   = macro_gen.make_short_label(name),
            target  = '',
            command = ('input /mount "%s"'):format(name),
            tooltip = name .. ' (Mount)',
            recast  = '',
        }
    elseif raw_k == 'cmd' then
        local label_src = tostring(id_or_name or '')
        local cmd_str = tostring(target_override or '')
        if cmd_str == '' then return nil, 'Missing command text' end
        return {
            kind    = 'cmd',
            name    = label_src ~= '' and label_src or cmd_str,
            label   = macro_gen.make_short_label(label_src ~= '' and label_src or cmd_str),
            target  = '',
            command = cmd_str,
            tooltip = (label_src ~= '' and label_src or cmd_str) .. ' (CMD)',
            recast  = '',
        }
    end

    local k = normalize_kind(kind)
    if not k then return nil, 'Unknown action kind: ' .. tostring(kind) end
    local tbl = get_table_for_kind(k)
    local entry = find_entry(tbl, id_or_name)
    if not entry then
        return nil, ('Could not find %s "%s"'):format(k, tostring(id_or_name))
    end

    local default_prefix = '/magic'
    if k == 'ja' then default_prefix = '/jobability'
    elseif k == 'ws' then default_prefix = '/weaponskill'
    elseif k == 'item' then default_prefix = '/item'
    end
    local prefix = entry.prefix or default_prefix
    local target = (target_override and target_override ~= '') and target_override or macro_gen.default_target(entry.targets)
    local cmd = ('input %s "%s" %s'):format(prefix, entry.en, target)
    local label = macro_gen.make_short_label(entry.en)

    return {
        kind    = k,
        name    = entry.en,
        label   = label,
        target  = target,
        command = cmd,
        tooltip = ('%s (%s)'):format(entry.en, k:upper()),
        recast  = '',
    }
end

function macro_gen.build_catalog()
    local catalog = {}
    local sets = {
        { kind = 'spell', tbl = res.spells },
        { kind = 'ja',    tbl = res.job_abilities },
        { kind = 'ws',    tbl = res.weapon_skills },
    }
    for _, s in ipairs(sets) do
        local temp = {}
        for _, v in pairs(s.tbl) do
            if v.en and v.en ~= '' and not v.unlearnable then
                local prefix = v.prefix or (s.kind == 'spell' and '/magic' or (s.kind == 'ja' and '/jobability' or '/weaponskill'))
                local target = macro_gen.default_target(v.targets)
                temp[#temp + 1] = {
                    kind    = s.kind,
                    name    = v.en,
                    label   = macro_gen.make_short_label(v.en),
                    target  = target,
                    command = ('input %s "%s" %s'):format(prefix, v.en, target),
                    tooltip = ('%s (%s)'):format(v.en, s.kind:upper()),
                }
            end
        end
        table.sort(temp, function(a, b) return a.name < b.name end)
        for _, item in ipairs(temp) do
            catalog[#catalog + 1] = item
        end
    end
    return catalog
end

return macro_gen
