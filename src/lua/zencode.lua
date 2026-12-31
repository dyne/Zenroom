--[[
--This file is part of zenroom
--
--Copyright (C) 2018-2026 Dyne.org foundation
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
--
--- <h1>Zencode language parser</h1>
--
-- <a href="https://dev.zenroom.org/zencode/">Zencode</a> is a Domain
-- Specific Language (DSL) made to be understood by humans. Its
-- purpose is detailed in <a
-- href="https://files.dyne.org/zenroom/Zencode_Whitepaper.pdf">the
-- Zencode Whitepaper</a> and DECODE EU project.
--
-- @module Zencode
--
-- @author Denis "Jaromil" Roio
-- @license AGPLv3
-- @copyright Dyne.org foundation 2018-2024
--
-- The Zenroom VM is capable of parsing specific scenarios written in
-- Zencode and execute high-level cryptographic operations described
-- in them; this is to facilitate the integration of complex
-- operations in software and the non-literate understanding of what a
-- distributed application does.
--
-- This section doesn't provide the documentation on how to write
-- Zencode. Refer to the links above to learn it. This documentation
-- continues to illustrate internals: how the Zencode direct-syntax
-- parser is made, how it integrates in the Zenroom memory model.

-- This is also the reference implementation to learn how to code
-- Zencode simple scenario using Zeroom's Lua.
--
-- @module Zencode

ZEN = {
	given_steps = {},
	when_steps = {},
	if_steps = {},
	endif_steps = { endif = function() return end }, --nop
	foreach_steps = {},
	endforeach_steps = { endforeach = function() return end }, --nop
	then_steps = {},
	schemas = {},
	branch = 0,
	branch_valid = 0,
	id = 0,
	checks = {version = false}, -- version, scenario checked, etc.
	OK = true, -- set false by asserts
	jump = nil,
	ITER_present = false,
	BRANCH_present = false,
	ITER = {}, -- foreach infos,
	ITER_parse = {},
	ITER_head = nil,
	traceback = {}, -- transferred into HEAP by zencode_begin
	linenum = 0,
	last_valid_statement = false,
	phase = "g"
}

local __maxmem <const> = _G['MAXMEM']
local function protected_error(err, fallback)
	if type(err) == 'string' and #err > 0 then
		return err
	end
	if err ~= nil and err ~= false then
		return tostring(err)
	end
	return fallback
end

local function gc()
	if collectgarbage'count' > __maxmem then
		collectgarbage'collect'
	end
end

local function register_statement(text, fn, steps, error_prefix, alias_steps)
	local statement <const> = text:lower()
	if steps[statement] then
		error(error_prefix .. statement, 2)
	end
	if alias_steps and alias_steps[statement] then
		error(error_prefix .. statement, 2)
	end
	steps[statement] = fn
	if alias_steps then
		alias_steps[statement] = fn
	end
end

local function register_runtime_statement(text, fn, steps, error_prefix, alias_steps)
	if ZENCODE_SCOPE == 'GIVEN' then
		return
	end
	register_statement(text, fn, steps, error_prefix, alias_steps)
end


function ZEN:add_schema(arr)
	local _illegal_schemas = {
		-- const
		whoami = true
	}
	for k, v in pairs(arr) do
		-- check overwrite / duplicate to avoid scenario namespace clash
		if self.schemas[k] then
			error('Add schema denied, already registered schema: ' .. k, 2)
		end
		if _illegal_schemas[k] then
			error('Add schema denied, reserved name: ' .. k, 2)
		end
		self.schemas[k] = v
	end
end

function ZEN:begin(new_heap)
   self:crumb()
   -- Reset parser/runtime state to avoid cross-run contamination on VM reuse.
   AST = {}
   self.branch = 0
   self.branch_valid = 0
   self.id = 0
   self.checks = { version = false }
   self.OK = true
   self.jump = nil
   self.ITER_present = false
   self.BRANCH_present = false
   self.ITER = {}
   self.ITER_parse = {}
   self.ITER_head = nil
   self.traceback = {}
   self.linenum = 0
   self.last_valid_statement = false
   self.phase = "g"
   self.branch_condition = nil
   self.branch_condition_failed = nil
   if new_heap then
	  -- TODO: setup with an existing HEAP
   else
	  IN  = {} -- Given processing, import global DATA from json
	  ACK = {} -- When processing,  destination for push*
	  OUT = {} -- print out
	  CODEC = {} -- metadata
	  CACHE = {} -- contract-wide computation cache
	  WHO = nil
	  traceback = {}
   end

	-- stateDiagram
    -- [*] --> Given
    -- Given --> When
    -- When --> Then
    -- state branch {
    --     IF
    --     when then
    --     --
    --     EndIF
    -- }
    -- When --> branch
    -- branch --> When
    -- Then --> [*]

	local function set_sentence(self, event, from, to, ctx)
	   local translate <const> = {
		  whenif = 'when',
		  thenif = 'then',
		  whenforeach = 'when',
		  whenforeachif = 'when',
		  whenifforeach = 'when',
		  foreachif = 'foreach',
		  ifforeach = 'if'
	   }
	   local current <const> = self.current
	   local index <const> = translate[current] or current
	   -- save in reg a pointer to array of statements
	   local reg <const> = ctx.Z[index .. '_steps']
	   -- Keep statement source trimmed for stable errors/traceback semantics.
	   local sentence <const> = trim(ctx.msg)
	   local linenum <const> = ctx.Z.linenum
	   ctx.Z.OK = false
	   xxx('Zencode parser from: ' .. from .. " to: "..to, 3)
	   assert(reg,'Callback register not found: ' .. current)
	   -- Hot normalization moved to zen_parse.c for performance.
	   local tt = normalize_zencode_statement(sentence, to)
	   --
	   local func <const> = reg[tt] -- lookup the statement
	   if func and luatype(func) == 'function' then
		  local args = {} -- handle multiple arguments in same string
		  -- Fast-path: most statements have no quoted arguments.
		  if string.find(sentence, "'", 1, true) then
			 for arg in string.gmatch(sentence, "'(.-)'") do
				-- convert all spaces to underscore in argument strings
				arg = uscore(arg, ' ', '_')
				table.insert(args, arg)
			 end
		  end
		  ctx.Z.id = ctx.Z.id + 1
		  -- AST data prototype
		  table.insert(
			 AST,
			 {
				id = ctx.Z.id, -- ordered number
				args = args, -- array of vars
				pattern = tt,
				source = sentence, -- source text
				section = current,
				from = from,
				to = to,
				hook = func,
				linenum = linenum,
				f = index == 'foreach' or nil,
				ef = index == 'endforeach' or nil,
				i = index == 'if' or nil,
				ei = index == 'endif' or nil
			 }
		  ) -- function
		  if index == 'foreach' then
			ctx.Z.ITER_present = true
			ctx.Z.ITER[ctx.Z.id] = { jump = ctx.Z.id, pos = 1 }
			table.insert(ctx.Z.ITER_parse, ctx.Z.id)
		  elseif index == 'endforeach' then
			local id = table.remove(ctx.Z.ITER_parse)
			ctx.Z.ITER[id].end_id = ctx.Z.id
		  end
		  ctx.Z.BRANCH_present = ctx.Z.BRANCH_present or index == 'if'
		  ctx.Z.OK = true
	   end
	   if not ctx.Z.OK and CONF.parser.strict_match then
		  ctx.Z.debug()
		  exitcode(1)
		  error('Zencode line '..linenum..' pattern not found ('..index..'): ' .. trim(sentence), 1)
		  return false
	   end
	   if not CONF.parser.strict_match then
		   if index == 'given' then
			   assert(not ctx.Z.last_valid_statement or ctx.Z.OK,
					  'Zencode line '..linenum..' found invalid statement after a valid one in the given phase: '..trim(sentence))
		   elseif index == 'then' then
			   assert(ctx.Z.last_valid_statement or not ctx.Z.OK,
					  'Zencode line '..linenum..' found valid statement after an invalid one in the then phase: '..trim(sentence))
		   else
			   assert(ctx.Z.OK, 'Zencode line '..linenum..' found invalid statement out of given or then phase: '..trim(sentence))
		   end
		   if not ctx.Z.OK then
			   table.insert(traceback, '-'..linenum..'	'..sentence)
			   fif(CONF.parser.strict_parse, warn, error)('Zencode line '..linenum..' pattern ignored: ' .. sentence, 1)
		   end
	   end
	   ctx.Z.last_valid_statement = ctx.Z.OK
	   return true
	end
	-- END local function set_sentence

	local function set_rule(text)
	   local tr = text.msg:gsub(' +', ' ') -- eliminate multiple internal spaces
	   local rule = strtok(trim(tr):lower())
	   local rules <const> = {
		  -- TODO: rule debug [ format | encoding ]
		  -- ['load'] = function(extension)
		  --	if not extension then return false end
		  --  act("zencode extension: "..extension)
		  --  require("zencode_"..extension)
		  -- 	return true
		  -- end,
		  ['check version'] = function (version)
			 -- TODO: check version of running VM
			 if not version then return false end
			 local ver = SEMVER(version)
			 if ver == ZENROOM_VERSION then
				act('Zencode version match: ' .. ZENROOM_VERSION.original)
			 elseif ver < ZENROOM_VERSION then
				warn('Zencode written for an older version: ' .. ver.original)
			 elseif ver > ZENROOM_VERSION then
				warn('Zencode written for a newer version: ' .. ver.original)
			 else
				error('Version check error: ' .. version)
			 end
			 text.Z.checks.version = true
			 return true
		  end,
		  ['input encoding'] = function (encoding)
			 if not encoding then return false end
			 CONF.input.encoding = input_encoding(encoding)
			 return true and CONF.input.encoding
		  end,
		  ['input format'] = function (format)
			 if not format then return false end
			 CONF.input.format = get_format(format)
			 return true and CONF.input.format
		  end,
		  ['input untagged'] = function ()
			 CONF.input.tagged = false
			 return true
		  end,
		  ['input number'] = function (what)
			if not what or what ~= 'strict' then return false end
			CONF.input.number_strict = true
			return true
		  end,
		  ['output encoding'] = function (encoding)
			 if not encoding then return false end
			 CONF.output.encoding = { fun = get_encoding_function(encoding),
									  name = encoding }
			 return true and CONF.output.encoding
		  end,
		  ['output format'] = function (format)
			 if not format then return false end
			 CONF.output.format = get_format(format)
			 return true and CONF.output.format
		  end,
		  ['output sorting'] = function(what)
			 if what == 'true' then
				CONF.output.sorting = true
			 else
				CONF.output.sorting = false
			 end
			 return true
		  end,
		  ['output versioning'] = function ()
			 CONF.output.versioning = true
			 return true
		  end,
		  ['unknown ignore'] = function ()
			 CONF.parser.strict_match = false
			 return true
		  end,
		  ['path separator'] = function (separator)
			if not separator or separator:len() ~= 1 then return false end
			CONF.path.separator = separator
			return true
		 end,
		  ['set'] = function (conf, value)
			 if not conf or not value then return false end
			 CONF[conf] = fif( tonumber(value), tonumber(value),
							   fif( value=='true', true,
									fif( value=='false', false,
										 value)))
			 return true
		  end,
	   }
	   local res
	   if rule[2] == 'set' then
		  res = rules[rule[2]](rule[3], rule[4])
	   else
		  res = rules[rule[2]..' '..rule[3]] and rules[rule[2]..' '..rule[3]](rule[4])
	   end
	   if res then act(text.msg) else error('Rule invalid: ' .. text.msg, 3) end
	   return res
	end
	-- END local function set_rule

	-- state machine callback events
	-- graph TD
	--     Given --> When
	--     IF --> When
	--     Then --> When
	--     Given --> IF
	--     When --> IF
	--     Then --> IF
	--     IF --> Then
	--     IF -> FOR
	--     When -> FOR
	--     FOR -> When
	--     FOR -> Then
	--     FOR -> IF
	--     FOR -> Then
	--     When --> Then
	--     Given --> Then
	local callbacks = {
	   -- msg is a table: { msg = "string", Z = stack (self) }
	   onscenario = function(self, event, from, to, msg)
		  -- first word until the colon
		  local scenarios =
			 strtok(string.match(trim(msg.msg):lower(), '[^:]+'))
		  for k, scen in ipairs(scenarios) do
			 if k ~= 1 then -- skip first (prefix)
				load_scenario('zencode_' .. trimq(scen))
				-- self:trace('Scenario ' .. scen)
				return
			 end
		  end
	   end,
	   onrule = function(self, event, from, to, msg)
		  -- process rules immediately
		  if msg then	set_rule(msg) end
	   end,
	   ongiven = set_sentence,
	   onthen = set_sentence,
	   onand = set_sentence
	}
	local events = {
	   {name = 'enter_rule', from = {'init', 'rule', 'scenario'}, to = 'rule'},
	   {name = 'enter_scenario', from = {'init', 'rule', 'scenario'}, to = 'scenario'},
	   {name = 'enter_given', from = {'init', 'rule', 'scenario'},	to = 'given'},
	   {name = 'enter_given', from = {'given'}, to = 'given'},
	   {name = 'enter_and', from = 'given', to = 'given'},
	}
	if CONF.exec.scope == 'full' then
	   -- rule output given-only
	   callbacks.onwhen = set_sentence
	   callbacks.onif = set_sentence
	   callbacks.onendif = set_sentence
	   callbacks.onwhenif = set_sentence
	   callbacks.onthenif = set_sentence
	   callbacks.onforeach = set_sentence
	   callbacks.onendforeach = set_sentence
	   callbacks.onwhenforeach = set_sentence
	   callbacks.onforeachif = set_sentence
	   callbacks.onwhenforeachif = set_sentence
	   callbacks.onifforeach = set_sentence
	   callbacks.onwhenifforeach = set_sentence
	   local extra_events <const> = {
		  {name = 'enter_when', from = {'given', 'when', 'then', 'endif', 'endforeach'}, to = 'when'},
		  {name = 'enter_then', from = {'given', 'when', 'then', 'endif', 'endforeach'}, to = 'then'},
		  {name = 'enter_if', from = {'if', 'given', 'when', 'then', 'endif', 'endforeach', 'whenif', 'thenif', 'endforeach', 'foreachif'}, to = 'if'},
		  {name = 'enter_whenif', from = {'if', 'whenif', 'thenif', 'endforeach', 'endif'}, to = 'whenif'},
		  {name = 'enter_thenif', from = {'if', 'whenif', 'thenif', 'endforeach', 'endif'}, to = 'thenif'},
		  {name = 'enter_endif', from = {'whenif', 'whenifforeach', 'thenif', 'endforeach', 'endif'}, to = 'endif'},
		  {name = 'enter_foreach', from = {'given', 'when', 'endif', 'foreach', 'endforeach', 'whenforeach'}, to = 'foreach'},
		  {name = 'enter_whenforeach', from = {'foreach', 'whenforeach', 'endif', 'endforeach'}, to = 'whenforeach'},
		  {name = 'enter_foreachif', from = {'if', 'whenif', 'endforeach', 'foreachif', 'whenforeachif', 'ifforeach', 'whenifforeach', 'endif'}, to = 'foreachif'},
		  {name = 'enter_whenforeachif', from = {'foreachif', 'whenforeachif', 'endif', 'endforeach'}, to = 'whenforeachif'},
		  {name = 'enter_ifforeach', from = {'foreach', 'whenforeach', 'ifforeach', 'whenifforeach', 'foreachif', 'whenforeachif', 'endif', 'endforeach' }, to = 'ifforeach'},
		  {name = 'enter_whenifforeach', from = {'ifforeach', 'whenifforeach', 'endforeach', 'endif'}, to = 'whenifforeach'},
		  {name = 'enter_endforeach', from = {'whenforeach', 'whenforeachif', 'endif', 'endforeach'}, to = 'endforeach'},
		  {name = 'enter_and', from = 'when', to = 'when'},
		  {name = 'enter_and', from = 'then', to = 'then'},
		  {name = 'enter_and', from = 'if', to = 'if'},
		  {name = 'enter_and', from = 'whenif', to = 'whenif'},
		  {name = 'enter_and', from = 'thenif', to = 'thenif'},
		  {name = 'enter_and', from = 'foreach', to = 'foreach'},
		  {name = 'enter_and', from = 'whenforeach', to = 'whenforeach'},
		  {name = 'enter_and', from = 'foreachif', to = 'foreachif'},
		  {name = 'enter_and', from = 'whenforeachif', to = 'whenforeachif'},
		  {name = 'enter_and', from = 'ifforeach', to = 'ifforeach'},
		  {name = 'enter_and', from = 'whenifforeach', to = 'whenifforeach'},
	   }
	   for _,v in pairs(extra_events) do table.insert(events, v) end
	end

	self.machine = MACHINE.create({
		initial = 'init',
		events = events,
		callbacks = callbacks
	})
	gc()
	-- Zencode init traceback
	return true
end

-- returns an iterator for newline termination
local function zencode_newline_iter(text)
	return text:gmatch("[^\r\n]*")
end
local function enter_branching_and_looping(type, info, prefixes, ln)
	local already_prefix = prefixes[1] == type
	if not already_prefix then
		table.insert(prefixes, 1, type)
	end
	table.insert(info, { ln, already_prefix })
	return prefixes[1]..(prefixes[2] or '')
end

local function end_branching_and_looping(type, info, prefixes, ln)
	local n = fif(type == 'if', 'branching', 'loop')
	if #info == 0 then
		error('Ivalid '..n..' closing at line '..ln..': nothing to be closed', 2)
	elseif prefixes[1] ~= type then
		error('Invalid '..n..' closing at line '..ln..': need to close first the '..prefixes[1], 2)
	end
	local rm = table.remove(info)
	if not rm[2] then
		table.remove(prefixes, 1)
	end
end
local function check_open_branching_or_looping(type, info)
	if #info == 0 then return end
	local err_lines = {}
	for _, v in pairs(info) do
		table.insert(err_lines, v[1])
	end
	error('Invalid '..type..' opened at line '..table.concat(err_lines, ', ')..' and never closed', 2)
end

function ZEN:parse(text)
   self:crumb()
   if #text < 9 then -- strlen("and debug") == 9
	  error("Zencode text too short to parse")
	  return false
   end
   local branching = {}
   local looping = {}
   local prefixes = {}
	   local parse_prefix <const> = parse_prefix -- optimization
	   local last_prefix
	   self.linenum = 0
	   local res = fif(CONF.parser.strict_parse, true, { ignored={}, invalid={} })
	   for line in zencode_newline_iter(text) do
		  self.linenum = self.linenum + 1
		  -- Prefix parsing in C already skips leading whitespace.
		  local prefix = parse_prefix(line)
		  --   xxx('Line: '.. text, 3)
		  -- max length for single zencode line is #define MAX_LINE
		  -- hard-coded inside zenroom.h
		  if not prefix then
			 if CONF.parser.strict_parse then
				error("Invalid Zencode line "..self.linenum..": "..line)
			 end
			 table.insert(res.invalid, {line, self.linenum, 'Invalid Zencode line'})
			 goto continue_line
		  elseif prefix == '' or string.sub(prefix,1,1) == '#' then
			 goto continue_line
		  end
			 self.OK = true
			 exitcode(0)
			 if CONF.exec.scope == 'given' and
			(prefix == 'when' or prefix == 'then'
			 or prefix == 'if' or prefix == 'foreach') then
			break -- stop parsing after given block
		 end

		if prefix == 'if' or (prefix == 'and' and last_prefix == 'if') then
			last_prefix = 'if'
			prefix = enter_branching_and_looping('if', branching, prefixes, self.linenum)
		elseif prefix == 'foreach' or (prefix == 'and' and last_prefix == 'foreach') then
			last_prefix = 'foreach'
			prefix = enter_branching_and_looping('foreach', looping, prefixes, self.linenum)
		elseif prefix == 'endif' then
			last_prefix = prefix
			end_branching_and_looping('if', branching, prefixes, self.linenum)
		elseif prefix == 'endforeach' then
			last_prefix = prefix
			end_branching_and_looping('foreach', looping, prefixes, self.linenum)
		else
			last_prefix = prefix
		end
		if prefix == 'when' or prefix == 'then' then
			prefix = prefix .. (prefixes[1] or '').. (prefixes[2] or '')
		end

		 if prefix == "when" or prefix == "if" or prefix == "foreach" then
			ZEN.phase = "w"
		 elseif prefix == "then" then
			ZEN.phase = "t"
		 end
		 -- try to enter the machine state named in prefix
		 -- xxx("Zencode machine enter_"..prefix..": "..text, 3)
		 local fm <const> = self.machine["enter_"..prefix]
		 if CONF.parser.strict_match == true and not fm then
			if CONF.parser.strict_parse then
			   error("Invalid Zencode prefix "..self.linenum..": '"..line.."'")
			end
			table.insert(res.invalid, {line, self.linenum, 'Invalid Zencode prefix'})
		 elseif not fm then
			if ZEN.phase == 'g' and not ZEN.last_valid_statement then
				if CONF.parser.strict_parse then
					table.insert(traceback, '-'..self.linenum..'  '..line)
					warn('Zencode line '..self.linenum..' pattern ignored: ' .. line, 1)
				else
					table.insert(res.ignored, {line, self.linenum})
				 end
			elseif ZEN.phase == 't' then
				ZEN.last_valid_statement = false
				if CONF.parser.strict_parse then
					table.insert(traceback, '-'..self.linenum..'  '..line)
					warn('Zencode line '..self.linenum..' pattern ignored: ' .. line, 1)
				 else
					table.insert(res.ignored, {line, self.linenum})
				 end
			else
				if CONF.parser.strict_parse then
					error("Invalid Zencode line "..self.linenum..": '"..line.."'")
				 else
					table.insert(res.invalid, {line, self.linenum, 'Invalid Zencode line'})
				 end
			end
		 else
				local ok, err <const> = pcall(fm, self.machine, { msg = line, Z = self })
				if not ok or (ok and not err) then
			   local errmsg <const> = protected_error(
				  err,
				  "Invalid transition from: "..self.machine.current.." to: "..line
			   )
			   if CONF.parser.strict_parse then
				  error(errmsg, 2)
			   end
			   if type(errmsg) == 'string' and errmsg.find(errmsg, 'pattern ignored') then
				  table.insert(res.ignored, {line, self.linenum})
			   else
				  table.insert(res.invalid, {line, self.linenum, errmsg or 'Invalid transition from '..self.machine.current})
			   end
			end
			 end
		  ::continue_line::
		  -- continue
	   end
	check_open_branching_or_looping('branching', branching)
	check_open_branching_or_looping('looping', looping)
	gc()
   if res == true then
	  return true
   else
	  return JSON.encode(res)
   end
end


local function IN_uscore(i)
	-- convert all element keys of IN to underscore
	local res = {}
    for k,v in pairs(i) do
	if luatype(v) == 'table' then
		 res[uscore(k)] = IN_uscore(v) -- recursion
	  else
		 res[uscore(k)] = v
	  end
   end
   return setmetatable(res, getmetatable(i))
end

-- return true: caller skip execution and go to ::continue::
-- return false: execute statement
local function manage_branching(stack, x)
	-- skip execution if If statement is the first in a ended loop
	if stack.ITER_head and stack.ITER_head.pos == 0 then return false end

	stack.branch_condition = nil
	local b = stack.branch
	local v = stack.branch_valid
	local s = x.section

	if x.i then
		stack.branch_condition = true
		stack.branch_condition_failed = false
		stack.branch = b+1
		if v == b then
			stack.branch_valid = v+1
			return false
		end
		return true
	elseif x.ei then
		if v == b then
			stack.branch_valid = v-1
		end
		stack.branch = b-1
		return true
	end
	return b ~= 0 and b > v
end

-- return true: caller skip execution and go to ::continue::
-- return false: execute statement
local function manage_foreach(stack, x, ci)
	local last_iter = stack.ITER_head
	-- if no foreach is defined skip all
	if not last_iter and not x.f then return false end
	if x.f then
		if last_iter and last_iter.pos == 0 then
			stack.jump = last_iter.end_id
			return true
		end
		stack.ITER_head = stack.ITER[x.id]
		if last_iter and stack.ITER_head.pos == 1 then
			stack.ITER_head.parent = last_iter
		end
		return false
	elseif x.ef then
		if last_iter.pos > 0 then
			last_iter.pos = last_iter.pos + 1
			stack.jump = last_iter.jump
			return true
		else
			last_iter.pos = 1
			last_iter = stack.ITER_head.parent
			stack.ITER_head = last_iter
		end
	end
	if last_iter then
		if last_iter.pos > MAXITER then
			error("Limit of iterations exceeded: " .. MAXITER)
		-- skip all statements on last (not valid) loop
		elseif last_iter.pos == 0 then
			stack.jump = last_iter.end_id
			return true
		end
	end
	return last_iter and last_iter.pos == 0
end

local function AST_iterator()
	local i = 0
	local AST_size <const> = table_size(AST)
	local manage
	if ZEN.ITER_present and ZEN.BRANCH_present then
		manage = function(z, v, j) return manage_branching(z, v) or manage_foreach(z, v, j) end
	elseif ZEN.ITER_present and not ZEN.BRANCH_present then
		manage = function(z, v, j) return manage_foreach(z, v, j) end
	elseif not ZEN.ITER_present and ZEN.BRANCH_present then
		manage = function(z, v, j) return manage_branching(z, v) end
	else
		manage = function(z, v, j) return false end
	end
	return function()
		i = i+1
		-- End of iteration (i exceeds the AST length)
		if i > AST_size then
			return nil
		end
		local value = AST[i]
		while i < AST_size and manage(ZEN, value, i) do
			if ZEN.jump then
				i = ZEN.jump - 1
				ZEN.jump = nil
			end
			i = i+1
			value = AST[i]
		end
		return value
	end
end

local guarded_given <const> = {
   ["''"] = 'bare',
   ["'' is valid"] = 'bare',
   ["'' in ''"] = 'section',
   ["'' from ''"] = 'section',
   ["'' named ''"] = 'named',
   ["'' named by ''"] = 'by_name',
   ["'' named '' in ''"] = 'named_in',
   ["'' named by '' in ''"] = 'by_name_in',
   ["'' in path ''"] = 'path',
   ["my ''"] = 'my',
   ["my '' is valid"] = 'my',
   ["my '' named ''"] = 'my_named',
   ["my '' named by ''"] = 'my_by_name',
}

local source_encodings <const> = {string = 1, base64 = 2, base58 = 3, hex = 4, integer = 5}
local fsp_input_encodings <const> = {
   url64 = 6, binary = 7, base32 = 8, base32crockford = 9, base32crockford_cs = 10
}
local key_producers <const> = {
   bbs = true, bbs_shake = true, bitcoin = true, credential = true, ecdh = true,
   eddsa = true, es256 = true, ethereum = true, fsp = true, mayo = true, reflow = true,
   schnorr = true, testnet = true,
}

local public_key_sources <const> = {
   bbs = true, bbs_shake = true, dilithium = true, eddsa = true, es256 = true,
   kyber = true, mayo = true, mldsa44 = true, mlkem512 = true, ntrup = true, rsa = true, schnorr = true,
}

local function key_source_names()
   local watched, loops = {}, {}
   for _, statement in ipairs(AST) do
      local pattern, args = statement.pattern, statement.args
      if statement.f then
         local aliases = {}
         local prefix
         if pattern == "'' in ''" then
            aliases[uscore(args[1])] = uscore(args[2])
         elseif pattern == "value prefix '' at same position in arrays '' and ''"
            or pattern == "value prefix '' across arrays '' and ''" then
            for i = 2, 3 do
               aliases[uscore(args[1] .. args[i])] = uscore(args[i])
            end
         elseif pattern == "value prefix '' at same position in arrays ''"
            or pattern == "value prefix '' across arrays ''" then
            prefix = uscore(args[1])
         end
         table.insert(loops, {aliases = aliases, prefix = prefix})
      elseif statement.ef then
         table.remove(loops)
      elseif pattern then
         local type_name = pattern:match("^create (.+) key with secret key ''$")
            or pattern:match("^create (.+) key with secret ''$")
         local pub_type = pattern:match("^create (.+) public key with secret key ''$")
         if (type_name and key_producers[uscore(type_name)]) or
            (pub_type and public_key_sources[uscore(pub_type)]) then
            local name = uscore(args[1])
            local collection
            for i = #loops, 1, -1 do
               local loop = loops[i]
               collection = loop.aliases[name]
               local prefix = loop.prefix
               if not collection and prefix and #name > #prefix
                  and name:sub(1, #prefix) == prefix then
                  collection = name:sub(#prefix + 1)
               end
               if collection then break end
            end
            watched[collection or name] = collection and 'array' or 'scalar'
         end
      end
   end
   return watched
end

local function source_name(kind, args)
   if kind == 'named' or kind == 'named_in' or kind == 'my_named' then return args[2] end
   if kind == 'path' then
      local parts = strtok(args[2], CONF.path.separator)
      return parts[#parts]
   end
   if kind ~= 'by_name' and kind ~= 'by_name_in' and kind ~= 'my_by_name' then return args[1] end
end

-- Recognize private destinations before decoding their input objects.
-- Dynamic selectors for keyring schemas are resolved by the native scanner.
function ZEN:keyring_input_plan()
   local routes, steps = {}, {}
   local watched, matched = key_source_names(), {}
   local actor, actor_from, actor_scope, actor_schema
   local keyring_schema <const> = self.schemas.keyring
   for _, statement in ipairs(AST) do
      if statement.section == 'given' then
         local args, pattern = statement.args, statement.pattern
         local schema = args[1]
         local direct = self.schemas[schema]
         local is_keyring = schema == 'keyring' or (keyring_schema and direct == keyring_schema)
         local collection = keyring_schema and schema and not direct
            and self:input_collection_schema(schema) == keyring_schema
         local kind = guarded_given[pattern]
         local declared_name = kind and source_name(kind, args)
         local source = declared_name and watched[uscore(declared_name)]
         local fsp_dynamic = (kind == 'by_name' or kind == 'by_name_in' or kind == 'my_by_name')
            and self.schemas.fsp_session and not is_keyring and schema ~= 'fsp_session'
            and (source_encodings[schema] or fsp_input_encodings[schema])
         local fsp_session = kind and (schema == 'fsp_session' or fsp_dynamic
            or (declared_name and uscore(declared_name) == 'fsp_session' and self.schemas.fsp_session))
         assert(not fsp_session or not source, 'FSP session cannot also be a key source')
         if pattern == "am ''" then
            actor, actor_from, actor_scope, actor_schema = args[1], nil, nil, nil
         elseif pattern == "my name is in '' named ''" or pattern == "my name is in '' named '' in ''" then
            assert(not is_keyring and not collection, 'Unsupported guarded keyring actor selector')
            actor, actor_schema, actor_from, actor_scope = nil, args[1], args[2], args[3]
         elseif is_keyring or source or fsp_session then
            assert(kind, 'Unsupported guarded keyring selector')
            local route
            if kind == 'bare' then
               route = {args[1]}
            elseif kind == 'section' then
               route = {args[2], args[1], pickin = true}
            elseif kind == 'named' then
               route = {args[2]}
            elseif kind == 'by_name' then
               route = {'', name_from = args[2]}
            elseif kind == 'named_in' then
               route = {args[3], args[2], pickin = true}
            elseif kind == 'by_name_in' then
               route = {args[3], '', name_from = args[2], pickin = true}
            elseif kind == 'path' then
               route = strtok(args[2], CONF.path.separator)
            else
               assert(actor or actor_from, 'No identity specified for guarded keyring')
               assert(not actor_from or actor_schema == 'string',
                      'Unsupported encoding for guarded keyring owner')
               local name_from, name = nil, args[1]
               if kind == 'my_named' then name = args[2] end
               if kind == 'my_by_name' then name_from, name = args[2], '' end
               route = {actor or '', name, name_from = name_from, owner_from = actor_from,
                        owner_scope = actor_scope, pickin = true}
            end
            assert(#route > 0, 'Empty guarded keyring path')
            route.validate_only = pattern == "'' is valid" or pattern == "my '' is valid"
            route.grouped = pattern == "'' from ''"
            if fsp_session then
               local encoding = schema == 'fsp_session' and CONF.input.encoding.encoding or schema
               route.source = assert(source_encodings[encoding] or fsp_input_encodings[encoding],
                                     'Unsupported guarded FSP session encoding')
               route.source_actor = kind == 'my' or kind == 'my_named' or kind == 'my_by_name'
               route.fsp_session = true
               route.fsp_dynamic = fsp_dynamic and true or nil
            elseif source then
               local encoding = source == 'array' and schema:match('^(%w+)_array$') or schema
               route.source = assert(source_encodings[encoding], 'Unsupported guarded key source encoding')
               route.source_array = source == 'array'
               route.source_actor = kind == 'my' or kind == 'my_named'
               local name = uscore(declared_name)
               matched[name] = matched[name] or not route.validate_only
            end
            table.insert(routes, route)
            steps[statement.id] = #routes
         elseif collection then
            error('Unsupported guarded keyring collection')
         end
      end
   end
   for name in pairs(watched) do
      assert(matched[name], 'No guarded key source declaration for ' .. name)
   end
   return routes, steps, {
      literal = actor,
      source = actor_schema == 'string' and actor_from or nil,
      scope = actor_scope,
      specified = actor ~= nil or actor_from ~= nil
   }
end


function ZEN:run(filtered_input)
   self:crumb()
   self.input_has_keyring = filtered_input and filtered_input.redacted or nil
   local guarded_steps = filtered_input and filtered_input.steps
   local guarded_present = filtered_input and filtered_input.present
   local guarded_active = filtered_input and filtered_input.active
   local guarded_routes = filtered_input and filtered_input.routes
   local key_discovery = {}
   local export_steps = filtered_input and filtered_input.exports
   local private_literal = filtered_input and filtered_input.private_literal
   local private_jwk = filtered_input and filtered_input.private_jwk
   local selected_exports = 0
   local max_statements = tonumber(CONF.parser.max_statements) or 1000000
   local executed_statements = 0
   local runtime_trace = function(x)
	  table.insert(traceback, '+'..x.linenum..'  '..x.source)
   end
   local runtime_error = function(x, err)
	  table.insert(traceback, '[!] Error at Zencode line '..x.linenum)
	  local msg <const> = protected_error(err)
	  if msg then table.insert(traceback, '[!] '..msg) end
   end
   -- runtime checks
   if not self.checks.version then
	  warn(
		 'Zencode is missing version check, please add: rule check version N.N.N'
	  )
   end
   -- HEAP setup
   -- The native ingress passes only documents with guarded values removed.
   -- In this mode a prelude's globals cannot replace the caller's inputs.
   local function merge(raw, check_collision)
	  for k, v in pairs(CONF.input.format.fun(raw) or {}) do
		 if check_collision and IN[k] then
			error("Object name collision in input: "..k)
		 end
		 IN[k] = v
	  end
   end
   if filtered_input then
	  for origin = 1, 3 do
		 if filtered_input[origin] then merge(filtered_input[origin], origin ~= 1) end
	  end
   else
	  if EXTRA then merge(EXTRA, false) EXTRA = nil end
	  if DATA then merge(DATA, true) DATA = nil end
	  if KEYS then merge(KEYS, true) KEYS = nil end
   end
   filtered_input = nil
   gc()

   -- convert all spaces in keys to underscore
   IN = IN_uscore(IN)
   ZEN.keyring_heap_check()

	-- EXEC zencode
	for x in AST_iterator() do
		-- trigger upon switch to when or then section
		if x.from == 'given' and x.to ~= 'given' then
			-- delete IN memory
			IN = {}
			gc()
		end
		-- HEAP integrity guard
		if CONF.heapguard then -- watchdog
			-- guard ACK's contents on section switch
			deepmap(zenguard, ACK)
			-- check that everythink in HEAP.ACK has a CODEC
			self:codecguard()
		end

			executed_statements = executed_statements + 1
			if executed_statements > max_statements then
				error("Zencode execution limit exceeded: "..max_statements.." statements")
			end
			self.OK = true
		exitcode(0)
		runtime_trace(x)
		local ok, err
		local guarded_route = guarded_steps and guarded_steps[x.id]
		local export_operation = export_steps and export_steps[x]
		if guarded_route and (guarded_active & (1 << (guarded_route - 1))) ~= 0 then
			ok = not CONF.missing.fatal or (guarded_present & (1 << (guarded_route - 1))) ~= 0
			err = 'Guarded keyring input is missing'
			if ok and CONF.exec.scope == 'given' then
				local route = guarded_routes[guarded_route]
				local name = route.fsp_dynamic and 'fsp_session' or uscore(route[#route])
				local schema = x.args[1]
				key_discovery[name] = {encoding = 'complex', zentype = 'e', name = name,
					schema = schema, root = #route > 1 and uscore(route[1]) or nil}
				if (guarded_present & (1 << (guarded_route - 1))) == 0 then
					key_discovery[name].missing = true
				end
			end
		elseif luatype(export_operation) == 'number' then
			selected_exports = selected_exports | export_operation
			ok = true
		elseif export_operation and private_literal(export_operation, WHO) then
			ok = true
		elseif private_jwk and x.pattern and x.pattern:match('^create jwk of .+ public key with private key$') then
			ok, err = private_jwk(x.hook, x)
		else
			ok, err = pcall(x.hook, table.unpack(x.args))
		end
		if not ok or not self.OK then
			local msg <const> = protected_error(err, x.source)
			runtime_error(x, msg)
			fatal({msg=msg, linenum=x.linenum}) -- traceback print inside
		end
		ZEN.keyring_heap_check()
		-- give a notice about the CACHE being used
		-- TODO: print it in debug
		if #CACHE > 0 then xxx('Contract CACHE is in use') end
		gc()
	end
   -- PRINT output
   self:ftrace('--- Zencode execution completed')
   if selected_exports ~= 0 or ZEN.keyring_pending_output() then
	  assert(type(OUT) == 'table', 'Guarded keyring export needs a JSON object')
	  if (selected_exports & 2) ~= 0 and WHO and luatype(OUT[WHO]) == 'table' and next(OUT[WHO]) == nil then
		 -- The native sink creates the actor object when it has no public members.
		 OUT[WHO] = nil
	  end
	  return selected_exports, JSON.encode(OUT), not not CONF.output.sorting, CONF.output.encoding.name
   end
   if CONF.exec.scope == 'full' then
	  if type(OUT) == 'table' then
		 self:ftrace('<<< Encoding { OUT } to JSON ')
		 -- this is all already encoded
		 -- needs to be formatted
		 -- was used CONF.output.format.fun
		 -- suspended until more formats are implemented
		 print( JSON.encode(OUT) )
		 self:ftrace('>>> Encoding successful')
	  else -- this should never occur in zencode, OUT is always a table
		 self:ftrace('<<< Printing OUT (plain format, not a table)')
		 print(OUT)
	  end
   elseif CONF.exec.scope == 'given' then
	  for name, codec in pairs(key_discovery) do CODEC[name] = codec end
	  print(JSON.encode({CODEC = CODEC}))
	  ZEN:debug(true) -- J64 HEAP and TRACE without input values
   end
   end

-------------------
-- ZENCODE WATCHDOG
-- assert all values in table are converted to zenroom types
-- used in zencode when transitioning out of given memory
function zenguard(val, key) -- AKA watchdog
   local tv <const> = type(val)
   if not (tv == 'boolean' or iszen(tv)) then
	   ZEN:debug(true)
	   error("Zenguard detected an invalid value in HEAP: "
			 ..key.." ("..type(val)..")", 3)
      return nil
   end
end
-- compare heap.ACK and heap.CODEC
function ZEN:codecguard()
   local left <const> = ACK
   local right <const> = CODEC
   local fatal <const> = CONF.missing.fatal
   for key1, value1 in pairs(left) do
      if right[key1] == nil then
		 self:debug()
		 error("Internal memory error: missing CODEC for "..key1)
		 return false, key1
      end
      -- TODO: base checks if CODEC matches
   end
   -- check for missing keys in tbl1
   for key2, _ in pairs(right) do
      if left[key2] == nil and fatal then
		 self:debug()
		 error("Internal memory error: unbound CODEC for "..key2)
		 return false, key2
      end
   end
   return true
end

------------------------------------------
-- ZENCODE STATEMENT DECLARATION FUNCTIONS
function Given(text, fn)
   register_statement(
      text,
      fn,
      ZEN.given_steps,
      'Conflicting GIVEN statement loaded by scenario: '
   )
end
function When(text, fn)
   register_runtime_statement(
      text,
      fn,
      ZEN.when_steps,
      'Conflicting WHEN statement loaded by scenario: '
   )
end
function IfWhen(text, fn)
   register_runtime_statement(
      text,
      fn,
      ZEN.if_steps,
      'Conflicting IF-WHEN statement loaded by scenario: ',
      ZEN.when_steps
   )
end
function Foreach(text, fn)
   register_runtime_statement(
      text,
      fn,
      ZEN.foreach_steps,
      'Conflicting FOREACH statement loaded by scenario: '
   )
end
function Then(text, fn)
   register_runtime_statement(
      text,
      fn,
      ZEN.then_steps,
      'Conflicting THEN statement loaded by scenario : '
   )
end

---------------------------
-- ZENCODE GLOBAL UTILITIES
function schema_accepts_extra_objects(dest_name, dest_codec)
	if not (dest_codec.zentype == 'e' and dest_codec.schema) then
		return false
	end
	local schema <const> = ZEN.schemas[dest_codec.schema]
	if luatype(schema) ~= 'table' or schema.schematype ~= 'open' then
		error("Schema is not open to accept extra objects: "..dest_name, 2)
	end
	return true
end

function pick_dictionary_path(path)
	local path_array <const> = strtok(uscore(path), CONF.path.separator)
	local root <const> = path_array[1]
	local codec <const> = CODEC[root]
	if not codec then
		error("Dictionary not found: "..root, 2)
	end
	if codec.zentype ~= 'd' then
		I.warn(codec)
		error("Not a dictionary: "..root, 2)
	end
	return root, path_array, codec
end

function resolve_dictionary_path(path, no_dest)
	local root, path_array, codec = pick_dictionary_path(path)
	local value, dest = pick_from_path(path, no_dest)
	return value, dest, root, path_array, codec
end

function mask_dictionary_path(path, enc)
	local root, path_array, codec = pick_dictionary_path(path)
	local keys = deepcopy(path_array)
	table.remove(keys, 1)
	if not codec.mask then
		codec.mask = { }
	end
	deepmask_set(codec.mask, keys, enc)
	return root, keys
end

function Iam(name)
	if name then
		zencode_assert(not WHO, 'Identity already defined in WHO')
		zencode_assert(type(name) == 'string', 'Own name not a string')
		WHO = uscore(name)
	else
		zencode_assert(WHO, 'No identity specified in WHO')
	end
	assert(ZEN.OK)
end
function have(obj) -- accepts arrays for depth checks
	local res
	-- depth check used in pick
	if luatype(obj) == 'table' then
		local prev = ACK
		for k, v in ipairs(obj) do
			res = prev[uscore(v)]
			if not res then
				error('Cannot find object: ' .. v, 2)
			end
			prev = res
		end
		return res
	end

	local name = uscore(trim(obj))
	res = ACK[name]
	if res == nil then
	   error('Cannot find object: ' .. name, 2)
	end
	local codec = CODEC[name]
	if not codec then error("CODEC not found: "..name, 2) end
	return res, codec
end
function empty(obj)
	-- convert all spaces to underscore in argument
	local name = uscore(obj)
	if ACK[name] or ZEN.keyring_kem_ref(name, WHO and uscore(WHO), true) then
		error('Cannot overwrite existing object: ' .. obj, 2)
	end
end
function mayhave(obj)
	-- TODO: accept arrays for depth checks as the `have` function
	local name = uscore(trim(obj))
	local res = ACK[name]
	if not res then
		warn(name .. " not found in DATA or KEYS")
		return nil
	end
	local codec = CODEC[name]
	if not codec then error("CODEC not found: "..name, 2) end
	return res, codec
end

function zencode_serialize(A)
   local t <const> = luatype(A)
   if t == 'table' then
      local res
      res = serialize(A)
      return OCTET.from_string(res.strings) .. res.octets
   elseif t == 'number' then
      return O.from_string(tostring(A))
   elseif t == 'string' then
      return O.from_string(A)
   else
      local zt <const> = type(A)
      if not iszen(zt) then
	 error('Cannot convert value to octet: '..zt, 2)
      end
      -- all zenroom types have :octet() method to export
      return A:octet()
   end
   error('Unknown type, cannot convert to octet: '..type(A), 2)
end

return ZEN
