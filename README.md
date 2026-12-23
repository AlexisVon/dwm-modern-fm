# dwm-modern-fm

Zero-config pure C11 TUI file manager for `dwm-modern`.

- Zero external library dependencies (libc + POSIX only).
- Reads `dwm-modern`'s existing configuration (`dwm-modern.conf` and `themes/<theme.name>.theme`) directly; falls back to built-in Gruvbox defaults (`dwm-st` + `nvim`).
- Self-bootstraps into `app.terminal` (`dwm-st -c dwm-modern-fm -t Files -e ...`) when launched without a TTY.
- Full keyboard and SGR mouse support (left click, double-click, wheel, right-click context menu, breadcrumb jump).

## Build & Install

```sh
make -j7
sudo make install
```

## Usage

```sh
dwm-modern-fm [path|file://uri]
dwm-modern-fm --check-config
dwm-modern-fm --version
```

### Optional `~/.dwmfmrc`
Override per-extension open/edit commands (both always launch detached new windows):

```text
[md]<open>(md-ui %path%)<edit>(code %path%)
[png,jpg,webp]<open>(nsxiv %path%)
[*]<edit>(dwm-st -e nvim %path%)
```

### Keys (Prototype)
- `j`/`k` or `Up`/`Down`: move selection
- `h`/`l` or `Left`/`Right`: parent / enter directory
- `g`/`G`, `PgUp`/`PgDn`: jump top / bottom / page
- `Enter`: enter directory or open file (`~/.dwmfmrc` `<open>` or `xdg-open`, detached)
- `e`: edit file in a new window (`~/.dwmfmrc` `<edit>` or `app.terminal -e app.editor`)
- `.`: toggle hidden files
- `~`: go to `$HOME`
- `/`: incremental filter (`Enter` keep, `Esc` clear)
- `q`: quit
