--- Plugin-wide state: configuration, parser process, current session.

local ParserClient = require("wave.ipc.client")
local Session = require("wave.session")
local builder = require("wave.install.builder")
local highlights = require("wave.ui.highlights")
local config = require("wave.config")
local picker = require("wave.ui.picker")
local log = require("wave.util.log")
local Actions = require("wave.actions")

local M = {}

---@type ParserClient|nil
local _client = nil

---@type Session|nil
local _session = nil

---@return Session|nil
function M.session()
  return _session
end

---@type string|nil
local _pending = nil
local _building = false

---@param binary string
---@return boolean
local function start(binary)
  _client = ParserClient.new(binary)
  if not _client:start() then
    log.error("Failed to start parser process")
    _client = nil
    return false
  end

  picker.setup(_client)
  highlights.apply()
  M._register_autocommands()
  return true
end

local function build_then_start()
  _building = true
  builder.build(config.options.build, function(ok)
    _building = false
    local path = _pending
    _pending = nil
    if ok and start(builder.binary) and path then M.open_file(path) end
  end)
end

--- Starts the parser, building it first when there is none yet. The build runs
--- in the background; a file opened meanwhile is shown once it is done.
---@param opts table|nil
---@return boolean
function M.setup(opts)
  config.setup(opts)
  if _client then
    _client:stop()
    _client = nil
  end

  local binary = config.options.parser_binary
  if binary or builder.is_built(config.options.build) then return start(binary or builder.binary) end
  if not _building then build_then_start() end
  return true
end

--- Builds the parser again, for example after changing `build`.
function M.rebuild()
  if _building then return end
  if _client then
    _client:stop()
    _client = nil
  end
  build_then_start()
end

---@return boolean
local function ensure_started()
  if _client then return true end
  if not _building then M.setup(config.options) end
  return _client ~= nil
end

---@param filepath string
function M.open_file(filepath)
  if not ensure_started() then
    if _building then
      _pending = filepath
      log.info("The parser is still building; the file opens when it is ready")
    end
    return
  end

  -- Pasted paths often carry trailing whitespace, which :WaveOpen passes through.
  local path = vim.fn.expand(vim.trim(filepath))
  if vim.fn.filereadable(path) == 0 then
    log.error("File not found: " .. path)
    return
  end

  if _session and _session.path == path then
    _session:show_viewer()
    return
  end

  if _session then
    _session:close()
    _session = nil
  end

  -- Show the window before the parse, so a large file does not look hung.
  local session = Session.new(_client, path)
  _session = session
  session:show_viewer()

  _client:open(path, function(resp)
    vim.schedule(function()
      -- Another file may have been opened while this one was parsing.
      if _session ~= session then return end

      if not resp.success then
        log.error("Failed to open: " .. (resp.error or "unknown"))
        session:close()
        _session = nil
        return
      end

      local info = resp.data
      session:loaded(info)
      log.info("Loaded: " .. session.file_name
        .. " (" .. info.format .. ", " .. info.var_count .. " signals)")
    end)
  end)
end

function M.reload()
  if not _session then return end
  local path = _session.path
  _session:close()
  _session = nil
  _client:close_file(function()
    vim.schedule(function() M.open_file(path) end)
  end)
end

function M.toggle_viewer()
  if _session then _session:toggle_viewer() end
end

function M.open_netlist()
  if _session then _session:toggle_netlist() end
end

function M.close_all()
  if _session then _session:close() end
end

function M.search_netlist()
  if not _session then
    log.warn("No file loaded")
    return
  end
  _session:prompt_add_trace()
end

---@param id string
function M.invoke(id)
  local action = Actions.by_id(id)
  if action and _session then Actions.invoke(action, _session) end
end

function M.stop()
  if _session then
    _session:close()
    _session = nil
  end
  if _client then
    _client:stop()
    _client = nil
  end
end

function M._register_autocommands()
  local group = vim.api.nvim_create_augroup("WavePlugin", { clear = true })

  vim.api.nvim_create_autocmd({ "BufWipeout", "BufDelete" }, {
    group = group,
    callback = function(args)
      if _session then _session:on_buffer_wiped(args.buf) end
    end,
  })

  vim.api.nvim_create_autocmd({ "VimResized", "WinResized" }, {
    group = group,
    callback = function()
      if _session then _session:render() end
    end,
  })

  vim.api.nvim_create_autocmd("ColorScheme", {
    group = group,
    callback = function() highlights.apply() end,
  })

  vim.api.nvim_create_autocmd("VimLeavePre", {
    group = group,
    callback = function() M.stop() end,
  })
end

return M
