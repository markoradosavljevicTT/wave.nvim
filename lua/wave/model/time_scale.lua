--- Time <-> waveform columns. Both directions live here so they cannot
--- drift apart and leave the cursor a column off its transition.

local TimeScale = {}
TimeScale.__index = TimeScale

--- Tolerance in columns, so an edge on a boundary in exact arithmetic falls
--- in the column to its left whatever the float rounding says.
local COL_EPS = 1e-9

---@param t0 number
---@param t1 number
---@param cols number
---@return TimeScale
function TimeScale.new(t0, t1, cols)
  return setmetatable({ t0 = t0, t1 = t1, range = t1 - t0, cols = cols }, TimeScale)
end

--- Column holding `t`, unclamped: the one whose span (left, right] contains
--- it. Every painter and the cursor go through this, so they cannot disagree.
---@param t number
---@return number
function TimeScale:col_of(t)
  return math.ceil((t - self.t0) / self.range * self.cols - COL_EPS) - 1
end

--- 0-indexed column for `t`, clamped to the visible columns.
---@param t number
---@return number
function TimeScale:to_col(t)
  if self.range <= 0 then return 0 end
  return math.max(0, math.min(self.cols - 1, self:col_of(t)))
end

--- Middle of `col`. A click reports the column it landed in, and only a time
--- inside that column maps back to it: to_time gives the left boundary, which
--- to_col's ceiling sends back to the column before.
---@param col number
---@return number
function TimeScale:center_of(col)
  return self.t0 + (col + 0.5) * (self.range / self.cols)
end

--- Time at the left edge of `col`.
---@param col number
---@return number
function TimeScale:to_time(col)
  return self.t0 + col * (self.range / self.cols)
end

return TimeScale
