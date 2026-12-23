# IDA 用户插件集

由本机 `~/.idapro/plugins` 与 IDA 安装目录插件迁移而来，通过
`starlight config ida` 部署到 `~/.idapro/plugins`。

包含：

- `LazyIDA.py`、`INP.py`、`locate_danger.py`、`vxhunter_ida_py3.py`
- `alleycat.py`、`codatify.py`、`fluorescence.py`、`funcprofiler.py`、
  `leafblower.py`、`localxrefs.py`、`mipslocalvars.py`、`mipsrop.py`、`rizzo.py`
- `keypatch.py`（需要 keystone）
- `idapcode.py`（需要 IDA Python 中可导入的 pypcode）
- `SyncPlugin.py` + `retsync/`（ret-sync）
- `dsync.py`、`d2d_server.py`（需要 decomp2dbg）
- `pwn_helper.so`（x86_64 IDA 9.5 预编译插件）

第三方插件保留各自许可与版权声明；`__pycache__` 未迁移。
