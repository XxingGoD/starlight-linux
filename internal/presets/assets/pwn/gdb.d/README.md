# PWN GDB 扩展自动加载

`~/.gdbinit` 启动时会按文件名顺序加载本目录下的 `*.gdb` 与 `*.py`。
可把 ret-sync、decomp2dbg、vheap、splitmind 等扩展脚本放在这里，
无需修改 `~/.gdbinit`；设置 `STARLIGHT_PWN_GDB_DIR` 可改用自定义目录。
