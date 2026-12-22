# wave.nvim

Waveform viewer for Neovim.

## Requirements

- Neovim ≥ 0.12
- `make`, a C++17 compiler, zlib and `git` (the parser is built on first use)

## Formats

VCD, FST and FSDB (FSDB needs a Verdi install).

## Installation

### lazy.nvim
```lua
{
  "markoradosavljevicTT/wave.nvim",
  opts = {},
}
```

### Built-in (`vim.pack.add`)
```lua
vim.pack.add({
  { src = "https://github.com/markoradosavljevicTT/wave.nvim" },
})
require("wave").setup({})
```


## Setup

```lua
require("wave").setup({
  build = {
    fsdb = false, -- true, or the Verdi FsdbReader dir: "/path/to/verdi/share/FsdbReader"
    args = {},    -- extra make arguments, e.g. { "OPT=-O3" }
  },
  parser_binary = nil, -- use this binary instead of building one
  mouse = true,
  colors = {
    signal = "#98c379",
    label  = "#5c6370",
  },
  keymaps = {
    close       = "q",
    scroll_left = "h",
    scroll_right = "l",
    zoom_in     = "i",
    zoom_out    = "o",
    prev_edge   = "H",
    next_edge   = "L",
    cursor      = "<Space>",
    netlist     = "n",
    del         = "dd",
    expand      = "<CR>",
    back        = "<Backspace>",
    search      = "f",
    down        = "j",
    up          = "k",
    top         = "gg",
    bottom      = "G",
    help        = "g?",
  },
})
```
