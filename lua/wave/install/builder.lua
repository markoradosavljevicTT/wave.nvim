--- Builds the parser from cmd/ with make: the first time it is needed, and
--- again on request. Nothing is downloaded.

local log = require("wave.util.log")

local M = {}

local ROOT = vim.fn.fnamemodify(debug.getinfo(1).source:sub(2), ":p:h:h:h:h")
local BUILD_DIR = ROOT .. "/cmd/build"
local LIBFST_SOURCE = ROOT .. "/cmd/third_party/libfst/src/fstapi.c"

M.binary = BUILD_DIR .. "/wave"

--- The binary is not rebuilt for other options: a build with FSDB reads
--- everything a plain one does, and `:WaveBuild` applies a changed `args`.
---@param build WaveBuild
---@return boolean
function M.is_built(build)
  if vim.fn.executable(M.binary) == 0 then return false end
  return not build.fsdb or vim.uv.fs_stat(BUILD_DIR .. "/.variant-1") ~= nil
end

---@param build WaveBuild
---@return string[][]
function M.commands(build)
  local make = { "make", "-C", ROOT .. "/cmd", "-j" .. vim.uv.available_parallelism() }
  if build.fsdb then
    make[#make + 1] = "FSDB=1"
    if type(build.fsdb) == "string" then
      make[#make + 1] = "FSDB_READER_HOME=" .. vim.fn.expand(build.fsdb)
    end
  end
  vim.list_extend(make, build.args)

  local commands = { make }
  if not vim.uv.fs_stat(LIBFST_SOURCE) then
    table.insert(commands, 1, { "git", "-C", ROOT, "submodule", "update", "--init", "--recursive" })
  end
  return commands
end

---@param text string
---@param count number
---@return string
local function tail(text, count)
  local lines = vim.split(vim.trim(text), "\n")
  return table.concat(vim.list_slice(lines, math.max(1, #lines - count + 1)), "\n")
end

---@param commands string[][]
---@param index number
---@param on_done fun(ok: boolean)
local function run(commands, index, on_done)
  local command = commands[index]
  if not command then return on_done(true) end

  local function finish(result)
    if result.code == 0 then return run(commands, index + 1, on_done) end
    local output = result.stderr ~= "" and result.stderr or result.stdout or ""
    log.error(("`%s` failed:\n%s"):format(table.concat(command, " "), tail(output, 15)))
    on_done(false)
  end

  local started, err = pcall(vim.system, command, { text = true }, vim.schedule_wrap(finish))
  if not started then
    log.error(("Cannot run %s: %s"):format(command[1], tostring(err)))
    on_done(false)
  end
end

---@param build WaveBuild
---@param on_done fun(ok: boolean)
function M.build(build, on_done)
  log.info("Building the parser...")
  run(M.commands(build), 1, function(ok)
    if ok then log.info("Parser built") end
    on_done(ok)
  end)
end

return M
