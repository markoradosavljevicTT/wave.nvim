-- Build configuration: the make command and when a rebuild is needed.
-- Usage: nvim --headless -u NONE -l tests/test_build.lua

package.path = package.path .. ";./lua/?.lua"

local builder = require("wave.install.builder")
local config = require("wave.config")

local passed, failed = 0, 0
local function check(name, ok, detail)
  if ok then
    passed = passed + 1
    print("  PASS: " .. name)
  else
    failed = failed + 1
    print("  FAIL: " .. name .. " -- " .. tostring(detail or ""))
  end
end

local function has(list, item)
  return vim.tbl_contains(list, item)
end

local plain = builder.commands({ fsdb = false, args = {} })
local make = plain[#plain]
check("runs make in cmd/", make[1] == "make" and make[3]:match("/cmd$") ~= nil, vim.inspect(make))
check("plain build has no FSDB flag", not has(make, "FSDB=1"))

make = builder.commands({ fsdb = true, args = {} })
make = make[#make]
check("fsdb = true turns FSDB on", has(make, "FSDB=1"))
check("fsdb = true leaves the reader to make", not vim.iter(make):any(function(a) return a:find("^FSDB_READER_HOME") end))

make = builder.commands({ fsdb = "/opt/verdi/FsdbReader", args = { "OPT=-O3" } })
make = make[#make]
check("fsdb path becomes FSDB_READER_HOME", has(make, "FSDB_READER_HOME=/opt/verdi/FsdbReader"))
check("extra args are passed to make", has(make, "OPT=-O3"))

check("a built plain binary satisfies a plain config", builder.is_built({ fsdb = false, args = {} })
  == (vim.fn.executable(builder.binary) == 1))

local problems = config.validate({ build = { fsdb = 3 } })
check("rejects a bad build.fsdb", #problems == 1, vim.inspect(problems))
problems = config.validate({ build = { colour = true } })
check("rejects an unknown build option", #problems == 1, vim.inspect(problems))
problems = config.validate({ build = { fsdb = "/x", args = { "A=1" } } })
check("accepts a valid build table", #problems == 0, vim.inspect(problems))

print(string.format("Results: %d passed, %d failed, %d total", passed, failed, passed + failed))
vim.cmd(failed == 0 and "qall!" or "cquit 1")
