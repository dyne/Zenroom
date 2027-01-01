--[[
--This file is part of zenroom
--
--Copyright (C) 2021-2026 Dyne.org foundation
--designed, written and maintained by Denis Roio <jaromil@dyne.org>
--
--This program is free software: you can redistribute it and/or modify
--it under the terms of the GNU Affero General Public License as
--published by the Free Software Foundation, either version 3 of the
--License, or (at your option) any later version.
--
--This program is distributed in the hope that it will be useful,
--but WITHOUT ANY WARRANTY; without even the implied warranty of
--MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
--GNU Affero General Public License for more details.
--
--You should have received a copy of the GNU Affero General Public License 
--along with this program.  If not, see <https://www.gnu.org/licenses/>.
--]]


local trace = {}
local errors <const> = setmetatable({}, {__mode = 'k'})

local function diagnostic(log)
    if LOGFMT == 'JSON' then
        printerr(JSON.raw_encode(log)..',')
    else
        printerr(log)
    end
end

local function compact(label, text)
    diagnostic('J64 '..label..': '..OCTET.from_string(text):base64())
end

function ZEN:reset_diagnostics()
    trace = {}
end

function ZEN:trace_step(statement)
    -- The registered pattern describes the operation; source and arguments can
    -- contain literals, including messages, credentials and encoded bytes.
    trace[#trace + 1] = '+'..statement.linenum..'  '..statement.section..' '..statement.pattern
end

function ZEN:trace_ignored(line)
    trace[#trace + 1] = '-'..line..'  pattern ignored'
end

function ZEN:trace_error(line, reason)
    trace[#trace + 1] = '[!] Error at Zencode line '..line
    trace[#trace + 1] = '[!] '..reason
end

function ZEN:ftrace(event)
    if DEBUG >= 3 then trace[#trace + 1] = ' D  ZEN:'..event end
end

-- A deliberately constructed diagnostic carries safe context across protected
-- calls. An arbitrary Lua error object or its __tostring is never rendered.
function ZEN:diagnostic_failure(message)
    local token = {}
    errors[token] = message
    error(token, 0)
end

function ZEN:diagnostic_message(err)
    if luatype(err) == 'table' then return errors[err] end
end

function ZEN:report_diagnostic(err, stage)
    pcall(self.debug, self)
    if stage then diagnostic('[!] '..stage) end
    diagnostic('[!] '..self:diagnostic_reason(err))
end

local reasons <const> = {
    ['AES-GCM authentication failed'] = true,
    ['AES-GCM encryption failed'] = true,
    ['AES-GCM tag must be 16 bytes'] = true,
    ['AES-GCM IV must be at least 12 bytes'] = true,
    ['AES-GCM key must be 16, 24 or 32 bytes'] = true,
    ['Invalid authentication of fsp ciphertext'] = true,
    ['Invalid authentication of fsp response'] = true,
    ['Guarded keyring input is missing'] = true,
    ['Guarded HEAP check exceeded its traversal bounds'] = true,
    ['Guarded reference in HEAP'] = true,
    ['Reserved keyring field in HEAP'] = true,
    ['Object not found'] = true,
    ['object not found'] = true,
    ['Cannot overwrite printed output codec'] = true,
    ['The issuer signature is not valid'] = true,
    ['Invalid DID document: invalid scheme'] = true,
    ['Invalid DID document: invalid method-name'] = true,
    ['Invalid DID document: invalid method specific identifier'] = true,
    ['Zencode text too short to parse'] = true,
    ['BBS signature can be done only on strings or an array of strings'] = true,
    ['Could not read the float number'] = true,
    ['Encoding not valid for integers'] = true,
    ['Negative integers can not be encoded'] = true,
    ['No identity specified in WHO'] = true,
    ['No identity specified: please use Given I am'] = true,
    ['Undesired data passed as input'] = true,
    ['The disclosure is not valid'] = true,
    ['The exp claim is not valid'] = true,
    ['The object with key fields must be a string array'] = true,
    ['JSON encode input is not a table'] = true,
    ['JSON decode input is not a encoded table'] = true,
    ['Hash algorithm not known'] = true,
    ['Cannot find key in pointer'] = true,
    ['The address has a wrong encoding'] = true,
}
local named_reasons <const> = {
    'Cannot find object', 'Cannot overwrite existing object', 'Dictionary not found',
    'Final key not found', 'Disclosure key not found', 'CODEC not found',
    'Pointer is an array but key is not a position number',
    'Key not found in object conversion',
    'Object is not a table', 'Not a dictionary',
    'Schema is not open to accept extra objects',
}
local prefix_reasons <const> = {
    ['Could not extract version number(s)'] = 'Could not extract version number(s)',
    ['Conversion format not supported: '] = 'Conversion format not supported',
    ['Could not read unix timestamp'] = 'Could not read unix timestamp',
    ['The JSON input is not valid: duplicate key '] = 'JSON duplicate key',
}
local encodings <const> = {
    def = true, complex = true, json = true, string = true,
    boolean = true, integer = true, float = true, number = true, time = true,
    hex = true, binary = true, base64 = true, url64 = true, base58 = true,
    base32 = true, base32crockford = true, base32crockford_cs = true,
    mnemonic = true, uuid = true,
}
local signatures <const> = {
    bbs = true, ['bbs shake'] = true, dilithium = true, ecdh = true,
    eddsa = true, es256 = true, ethereum = true, mayo = true,
    mldsa44 = true, rsa = true, schnorr = true,
}
local move_hint <const> = "\nTo copy/move element in existing element use:\nWhen I move/copy '' from '' in ''"

-- The grammar gives quoted operands several roles. Only the positions that
-- identify objects or paths can authorize a label in automatic diagnostics.
local name_positions <const> = {
    given = {
        ["''"] = {1}, ["'' in ''"] = {1, 2}, ["'' from ''"] = {1, 2},
        ["'' public key from ''"] = {2}, ["'' named ''"] = {2},
        ["'' named by ''"] = {2}, ["'' named '' in ''"] = {2, 3},
        ["'' named by '' in ''"] = {2, 3}, ["'' in path ''"] = {path = 2},
        ["my ''"] = {1}, ["my '' named ''"] = {2}, ["my '' named by ''"] = {2},
        ["'' is valid"] = {1}, ["my '' is valid"] = {1},
        ["rename '' to ''"] = {1, 2}, ["am ''"] = {1},
        ["my name is in '' named ''"] = {2}, ["my name is in '' named '' in ''"] = {2, 3},
        ["decode dictionary path '' as ''"] = {path = 1},
    },
    when = {
        ["write string '' in ''"] = {2}, ["write number '' in ''"] = {2},
        ["set '' to '' as ''"] = {1}, ["set '' to '' base ''"] = {1},
        ["append string '' to ''"] = {2}, ["prepend string '' to ''"] = {2},
        ["create ''"] = {1}, ["create '' named ''"] = {2}, ["create random ''"] = {1},
        ["rename '' to ''"] = {1, 2}, ["enter '' with pointer"] = {1},
        ["copy '' from '' to ''"] = {1, 2, 3}, ["move '' from '' to ''"] = {1, 2, 3},
        ["encrypt '' with aes gcm using key '' and iv ''"] = {1, 2, 3},
        ["encrypt '' with aes gcm using key '' and iv '' and header ''"] = {1, 2, 3, 4},
        ["decrypt '' with aes gcm using key '' and iv '' and tag ''"] = {1, 2, 3, 4},
        ["decrypt '' with aes gcm using key '' and iv '' and tag '' and header ''"] = {1, 2, 3, 4, 5},
    },
    ["if"] = {},
    ["then"] = {
        ["print ''"] = {1}, ["print '' as ''"] = {1}, ["print my ''"] = {1},
        ["print my '' as ''"] = {1}, ["print '' from ''"] = {1, 2},
        ["print '' from '' as ''"] = {1, 2}, ["print '' from '' as '' in ''"] = {1, 2, 4},
        ["print '' as '' in ''"] = {1, 3}, ["print my '' from '' as ''"] = {1, 2},
        ["print my '' from ''"] = {1, 2}, ["print my name in ''"] = {1},
        ["print data from ''"] = {1}, ["print data from '' as ''"] = {1},
        ["print my data from ''"] = {1}, ["print my data from '' as ''"] = {1},
        ["print object named by ''"] = {1}, ["encode dictionary path '' as ''"] = {path = 1},
    },
}

-- IfWhen verification statements take the message, signature and signer as
-- object labels in either section.
local verification_names <const> = {1, 2, 3}
for algorithm in next, signatures do
    local pattern = "verify '' has a "..algorithm.." signature in '' by ''"
    name_positions.when[pattern] = verification_names
    name_positions["if"][pattern] = verification_names
end

local function declared_names()
    local names = {}
    if luatype(AST) ~= 'table' then return names end
    for _, statement in ipairs(AST) do
        local section = statement.section:match('^given') or statement.section:match('^when')
            or statement.section:match('^then') or statement.section:match('^if')
        local patterns = name_positions[section]
        local slots = patterns and patterns[statement.pattern]
        if slots then
            for _, index in ipairs(slots) do
                local name = statement.args[index]
                if name then names[name] = true end
            end
            local path = slots.path and statement.args[slots.path]
            if path then
                names[path] = true
                for _, part in ipairs(strtok(path, CONF.path.separator)) do names[part] = true end
            end
        end
    end
    return names
end

local function statement_name(names, name)
    if names[name] then return ZEN:diagnostic_name(name) end
end

function ZEN:diagnostic_reason(err)
    local message = self:diagnostic_message(err)
    if message then return message end
    if luatype(err) == 'string' then
        -- Lua and native exceptions often add an internal source location.
        -- Match a fixed explanation and emit only the allowlisted text.
        local body = err:match('^[^\n]-:%d+: (.*)$') or err
        body = body:match('^fatal [%w_]+: (.*)$') or body
        if reasons[body] then return body end
        for prefix, reason in next, prefix_reasons do
            if body:sub(1, #prefix) == prefix then return reason end
        end
        local limit = 'Limit of iterations exceeded: '..MAXITER
        if body == limit then return limit end
        local guarded_reason = self.keyring_diagnostic_reason(body)
        if guarded_reason then return guarded_reason end
        local names = declared_names()
        for _, reason in ipairs(named_reasons) do
            local prefix = reason..': '
            if body:sub(1, #prefix) == prefix then
                local name, hint = body:sub(#prefix + 1), ''
                if reason == 'Cannot overwrite existing object' and name:sub(-#move_hint) == move_hint then
                    name, hint = name:sub(1, -#move_hint - 1), move_hint
                end
                local label = statement_name(names, name)
                return (label and prefix..label or reason)..hint
            end
        end
        local algorithm, actor = body:match('^The ([%w ]+) signature by (.+) is not authentic$')
        if signatures[algorithm] then
            local label = statement_name(names, actor)
            return 'The '..algorithm..' signature'..(label and ' by '..label or '')..' is not authentic'
        end
        local shape, path = body:match('^Incorrect data type, expected (%a+) for (.+)$')
        if shape == 'array' or shape == 'dictionary' then
            local label = statement_name(names, path)
            return 'Incorrect data type, expected '..shape..(label and ' for '..label or '')
        end
        local object, encoding = body:match('^Cannot decode (.+) with encoding (.+)$')
        if encodings[encoding] then
            local label = statement_name(names, object)
            return 'Cannot decode'..(label and ' '..label or ' object')..' with encoding '..encoding
        end
        local root, key, required = body:match("^Incorrect encoding in (.+): key '(.*)' is not a (.+)$")
        if encodings[required] then
            local label, member = statement_name(names, root), statement_name(names, key)
            if label and member then
                return "Incorrect encoding in "..label..": key '"..member.."' is not a "..required
            end
            return 'Incorrect input encoding: expected '..required
        end
        local absent = body:match("^Cannot find '(.*)' anywhere %(null value%?%)$")
        if absent then
            local label = statement_name(names, absent)
            return label and "Cannot find '"..label.."' anywhere (null value?)" or 'Cannot find input object'
        end
        local missing_key = body:match('^Key (.+) not found in result$')
        if missing_key then
            local label = statement_name(names, missing_key)
            return 'Key'..(label and ' '..label or '')..' not found in result'
        end
        local field = body:match('^The field (.+) is not a key in the object$')
        if field then return 'Field is not a key in the object' end
        if body:match('^Cannot overwrite: .+ in .+$') then return 'Cannot overwrite existing field' end
        if body:match('^.+ not found in the did document .+$') then return 'Public key not found in the DID document' end
        if body:match('^The signer id in proof is different from the one in .+$') then
            return 'The signer id in proof is different from the signer DID document'
        end
        local date = body:match('^Date table (.+) can not be converted to timestamp, .+ < 1970$')
        if date then
            local label = statement_name(names, date)
            return 'Date table'..(label and ' '..label or '')..' cannot be converted to timestamp: year before 1970'
        end
    end
    return 'Operation failed'
end

function ZEN:debug_traceback()
    if CONF.debug.format == 'compact' then
        compact('TRACE', JSON.raw_encode(trace))
    else
        for _, record in ipairs(trace) do diagnostic(record) end
    end
end
Given("backtrace", function() ZEN:debug_traceback() end)
When("backtrace", function() ZEN:debug_traceback() end)
Then("backtrace", function() ZEN:debug_traceback() end)
Given("trace", function() ZEN:debug_traceback() end)
When("trace", function() ZEN:debug_traceback() end)
Then("trace", function() ZEN:debug_traceback() end)

local native_types <const> = {
    ['zenroom.octet'] = true, ['zenroom.big'] = true, ['zenroom.float'] = true,
    ['zenroom.time'] = true, ['zenroom.ecp'] = true, ['zenroom.ecp2'] = true,
    ['zenroom.fp12'] = true, ['zenroom.hash'] = true, ['zenroom.aes'] = true,
}
local zentypes <const> = {a = true, d = true, e = true}
local getmetatable <const> = debug.getmetatable

function ZEN:diagnostic_type(value)
    local kind = luatype(value)
    if kind == 'userdata' then
        local mt = getmetatable(value)
        local name = mt and rawget(mt, '__name')
        if native_types[name] then return name end
    end
    return kind
end

function ZEN:diagnostic_name(name)
    local kind = luatype(name)
    if kind == 'number' then return tostring(name) end
    if kind == 'string' and #name <= 128 and not name:find('%c') and utf8.len(name) then return name end
    return '<redacted name>'
end

function ZEN:diagnostic_slot(name)
    if declared_names()[name] then return self:diagnostic_name(name) end
    return '<redacted name>'
end

local function project_codec(names)
    local projected = {}
    if luatype(CODEC) ~= 'table' then return projected end
    for name, codec in next, CODEC do
        if luatype(codec) == 'table' and (not names or names[name]) then
            local label = names and ZEN:diagnostic_name(name) or name
            local entry = {name = label}
            local encoding = rawget(codec, 'encoding')
            local zentype = rawget(codec, 'zentype')
            local schema = rawget(codec, 'schema')
            local bintype = rawget(codec, 'bintype')
            if encodings[encoding] then entry.encoding = encoding end
            if zentypes[zentype] then entry.zentype = zentype end
            if luatype(ZEN.schemas) == 'table' and rawget(ZEN.schemas, schema) then
                entry.schema = ZEN:diagnostic_name(schema)
            end
            if native_types[bintype] then entry.bintype = bintype end
            if rawget(codec, 'missing') == true then entry.missing = true end
            if not names then
                -- Discovery returns path labels as part of its public schema.
                -- They are omitted from diagnostic copies.
                local root = rawget(codec, 'root')
                if luatype(root) == 'string' then entry.root = root end
            end
            projected[label] = entry
        end
    end
    return projected
end

function ZEN:discovery_codec()
    return project_codec()
end

local function project_heap(values, names)
    local projected = {}
    if luatype(values) ~= 'table' then return '<'..ZEN:diagnostic_type(values)..'>' end
    -- Only diagnostic slot labels and immediate types are needed. A nested
    -- dictionary can contain payload bytes in its keys as well as its values.
    for name, value in next, values do
        if names[name] then
            projected[ZEN:diagnostic_name(name)] = '<'..ZEN:diagnostic_type(value)..'>'
        end
    end
    return projected
end

local function debug_heap_schema()
    local names = declared_names()
    local heap = I.inspect({
        a_CODEC_ack = project_codec(names),
        b_GIVEN_in = {}, -- raw input labels are not diagnostic metadata
        c_WHEN_ack = project_heap(ACK, names),
        d_THEN_out = project_heap(OUT, names),
    })
    if CONF.debug.format == 'compact' then
        compact('HEAP', heap)
    else
        diagnostic('[W]  '..heap)
    end
end


zencode_assert = function(condition, errmsg)
    if condition then return true end
    if ZEN.branch_condition then
        if not ZEN.branch_condition_failed then
            ZEN.branch_valid = ZEN.branch_valid - 1
            ZEN.branch_condition_failed = true
        end
        return false
    end
    ZEN.OK = false
    exitcode(1)
    error(errmsg, 3)
end

function ZEN:debug()
    debug_heap_schema()
    self:debug_traceback()
end

-- local function debug_obj_dump()
-- local function debug_obj_schema()

Given("debug", function() ZEN:debug() end)
When("debug",  function() ZEN:debug() end)
Then("debug",  function() ZEN:debug() end)

Given("schema", function() debug_heap_schema() end)
When("schema",  function() debug_heap_schema() end)
Then("schema",  function() debug_heap_schema() end)

function debug_codec()
    diagnostic('[W]  '..I.inspect({CODEC = project_codec(declared_names())}))
end

Given("break", function() ZEN.OK = false end)
When("break",  function() ZEN.OK = false end)
Then("break",  function() ZEN.OK = false end)

Given("codec", function() debug_codec() end)
When("codec", function() debug_codec() end)
Then("codec", function() debug_codec() end)

local function debug_config()
    diagnostic('[W]  '..I.inspect({
        heapguard = CONF.heapguard == true,
        strict_match = CONF.parser.strict_match == true,
        strict_parse = CONF.parser.strict_parse == true,
        missing_fatal = CONF.missing.fatal == true,
        scope = CONF.exec.scope == 'given' and 'given' or 'full',
    }))
end
Given("config", debug_config)
When("config", debug_config)
Then("config", debug_config)

Then("print codec", function()
		if OUT.codec then
		   error("Cannot overwrite printed output codec", 2)
		end
		OUT.codec = CODEC
end)
