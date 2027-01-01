-- A stand-in for Cheat Engine, enough to run resources/decky_gcm.lua.
-- Usage: lua5.3 cheat-engine.lua <bridge script> <scenario> <empty folder>
-- The scenario drives it with tick(), send() and emit(); see do-not-break.test.mjs.
local bridge, scenario, folder = arg[1], arg[2], arg[3]

NOW, CPU = 1000, 0
ENV = { GCM_TABLE = "Z:\\t\\Table.ct", GCM_RUNTIME = folder, GCM_LOG = folder .. "/bridge.log" }
os.getenv = function(name) return ENV[name] end
os.time = function() return NOW end
os.clock = function() return CPU end
local date = os.date
os.date = function(format) return date(format, NOW) end
local open, rename, remove = io.open, os.rename, os.remove
local function unix(path) return (path:gsub("\\", "/")) end
WRITES = 0
io.open = function(path, mode)
  if mode == "w" and path:find("state.json", 1, true) then WRITES = WRITES + 1 end
  return open(unix(path), mode)
end
os.rename = function(from, to) return rename(unix(from), unix(to)) end
os.remove = function(path) return remove(unix(path)) end

vtByte, vtWord, vtDword, vtQword, vtSingle, vtDouble, vtString, vtUnicodeString = 0, 1, 2, 3, 4, 5, 6, 7
vtByteArray, vtBinary, vtAutoAssembler, vtPointer, vtCustom, vtGrouped = 8, 9, 11, 12, 13, 14
-- As in Cheat Engine's defines.lua: one lower than what its program reports.
afInaccessible, afGenericAutoAssembler, afAllocateFailure, afSyntaxError, afSyntaxErrorInLua = 0, 1, 2, 3, 4
afStructureDefinitionError, afAssertFailure, afAOBModuleNotFound, afAOBNotFound = 5, 6, 7, 8
afIncludeNotFound, afDLLInjectionFailure = 9, 10

-- Text no number can be read from raises an error inside Cheat Engine that skips
-- every pcall of the script: here the tick is left and never resumed.
local NUMBERS = { [vtByte] = true, [vtWord] = true, [vtDword] = true, [vtQword] = true, [vtSingle] = true, [vtDouble] = true }
local records = {}
-- `fields.fails` is the code Cheat Engine gives when the script cannot be switched on.
function entry(fields)
  local data = { Count = 0, DropDownCount = 0, Active = false, Value = "5", Type = vtDword, Description = "Entry " .. fields.ID }
  for key, value in pairs(fields) do data[key] = value end
  local record = setmetatable({}, {
    __index = data,
    __newindex = function(self, key, value)
      if key == "Value" and NUMBERS[data.Type] and not tonumber((value:gsub(",", "."))) then coroutine.yield("lost") end
      if key == "Active" and value and data.fails then
        if self.OnActivationFailure then self.OnActivationFailure(self, data.fails, "details") end
        return
      end
      data[key] = value
    end,
  })
  records[#records + 1] = record
  return record
end
function getAddressList()
  local list = { Count = #records, MemoryRecord = {} }
  for i, record in ipairs(records) do list.MemoryRecord[i - 1] = record end
  list.getMemoryRecordByID = function(id)
    for _, record in ipairs(records) do if record.ID == id then return record end end
  end
  return list
end

PID, PROCESSES, OPENED = 7, { [7] = "game.exe" }, {}
function getOpenedProcessID() return PID end
function getProcessList() return PROCESSES end
function getWindowlist() return {} end
function openProcess(target) OPENED[#OPENED + 1] = target end
FORMS = {}
function getFormCount() return #FORMS end
function getForm(index) return FORMS[index + 1] end
function getMainForm() return FORMS[1] end
function getScreenWidth() return 1280 end
function getScreenHeight() return 800 end
SAFETY = true
function setThreadSafetyCheck(on) SAFETY = on end
function createStringStream(text) return { text = text, destroy = function() end } end
function loadTable(stream) LOADED = stream.text; return true end
CE64, TARGET64, RUN, CLOSED = true, true, {}, false
function cheatEngineIs64Bit() return CE64 end
function targetIs64Bit() return TARGET64 end
function runCommand(program, arguments) RUN[#RUN + 1] = program .. " " .. table.concat(arguments, " "); return "", RUN_CODE or 0 end
function closeCE() CLOSED = true end
function createTimer() TIMER = {}; return TIMER end

function start() assert(loadfile(bridge))() end
-- One run of the timer, if the script left it on.
function tick()
  if not (TIMER and TIMER.Enabled) then return false end
  local run = coroutine.create(TIMER.OnTimer)
  local ok, result = coroutine.resume(run)
  assert(ok, result)
  return coroutine.status(run) == "dead"
end
local number = 0
function send(json)
  number = number + 1
  local file = open(folder .. "/commands.jsonl", "a")
  file:write('{"n":' .. number .. "," .. json .. "}\n")
  file:close()
end
function emit(name, value) print(name .. "\t" .. tostring(value)) end
function emitState(name)
  local file = open(folder .. "/state.json")
  print((name or "state") .. "\t" .. (file and file:read("a") or "null"))
  if file then file:close() end
end

assert(load(scenario, "scenario"))()
