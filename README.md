# TCRepoBranch

Total Commander 内容插件（WDX）：在文件列表里加自定义列，显示某个文件/目录属于哪个 **SVN 分支**或 **Git 分支**，以及它的远端地址。

- 插件名（TC 插件列表里显示的名字）：`TCRepoBranch`
- 插件文件：`TCRepoBranch.wdx`（32 位）/ `TCRepoBranch.wdx64`（64 位）
- 自定义列里显示为 `TCRepoBranch.Branch`、`TCRepoBranch.RepoType`、`TCRepoBranch.RemoteUrl`、`TCRepoBranch.RepoRoot`

## 提供的字段

| 字段 | 含义 | 示例 |
|---|---|---|
| `Branch` | 当前所处分支 | `trunk`、`1.2.x`、`feature/login`、`(a1b2c3d detached)` |
| `RepoType` | 仓库类型 | `SVN` / `Git` |
| `RemoteUrl` | 远端地址 | `https://github.com/user/repo.git`、`svn://host/repo/trunk`、`file:///D:/repo/branches/dev` |
| `RepoRoot` | 工作副本根目录绝对路径 | `D:\work\proj` |

不是 SVN/Git 工作副本的条目，四列都为空。

`RemoteUrl` 的取法：
- Git：读 `.git\config` 里 `[remote "origin"]` 的 url；没有 origin 就取第一个 remote 的 url；一个都没有则为空。
  支持 `.git` 是文件的 worktree / submodule（`gitdir:` 指向别处）与 `commondir` 间接层。
- SVN：取 `svn info --xml` 的 `<url>`（即当前 URL，`switch` 后随之变化），不是仓库根 URL。

## 判定规则

1. 从条目所在目录开始**逐级向上**找 `.svn` 或 `.git`，先碰到谁算谁（嵌套仓库＝最近的那个赢）。
   所以：SVN 工作副本检出在某个 Git 仓库目录内部时，该 SVN 目录显示 SVN 信息，Git 仓库里其它文件显示 Git 信息。
2. **Git**：直接读 `<repo>\.git\HEAD`，不启动 git.exe。
   - `ref: refs/heads/<name>` → 分支名
   - 分离头指针 → `(前7位sha detached)`
   - `.git` 是文件（worktree / submodule，内容为 `gitdir: ...`）时，顺着 gitdir 读 HEAD
   - `.git` 目录存在但里面没有 `HEAD`（残缺/误建目录）→ **不**当作 Git 仓库，继续向上找
3. **SVN**：对工作副本根执行一次 `svn info --xml`，取 `relative-url`：
   - `^/trunk` → `trunk`
   - `^/branches/x`、`^/tags/v1` → `x`、`v1`
   - 非标准布局 → 若路径里能按整段找到 `trunk`/`branches`/`tags` 就用它，否则显示相对仓库根的路径（不猜、不编）

## 安装

### 方式 0：下载 Release 里的 zip
在 [Releases](https://github.com/muddle216/tc-repo-branch/releases) 下载 `TCRepoBranch-v*.zip`，用 TC 打开它双击安装即可（内含 32/64 位 DLL 与 `pluginst.inf`）。自己从源码编译见下文“编译”。

### 方式 A：TC 内置安装器（推荐）
1. 用 TC 打开 `dist\TCRepoBranch-v*.zip`，双击 → 按提示安装（前提：配置 → 选项 → 打包程序里勾选“将压缩包当作目录处理”）。
2. 配置 → 选项 → 插件 → 内容插件，确认列表里出现 `TCRepoBranch`。

### 方式 B：手工注册
1. 把 `TCRepoBranch.wdx` 和 `TCRepoBranch.wdx64` 放进同一个目录（如 `D:\Program Files\totalcmd\Plugins\wdx\TCRepoBranch\`）。
2. TC：配置 → 选项 → 插件 → 内容插件 → 配置 → 添加，选中 `TCRepoBranch.wdx`。
3. 64 位 TC 会自动找同目录下改名加 `64` 的那个文件，无需再添加一次。

> **手改 ini 注册时的坑（实测 TC 11.58）**：`[ContentPlugins]` 的编号必须**从 0 连续**开始——
> `0=<wdx 全路径>`、`0_detect=`（无 detect string 就留空）、`0_flags=0`、`0_date=<DLL 修改时间的 unix 秒>`。
> 如果从 `1=` 开始（0 缺失），TC 读到断档就停止枚举，插件不会被加载，自定义列里表现为全部显示 `<?>`。
> 另外 64 位 TC 的 ini 里也有一个空的 `[ContentPlugins64]` 段，实测注册写在 `[ContentPlugins]` 即可生效。

### 一键配好列（不用一列一列点）

```powershell
powershell -ExecutionPolicy Bypass -File .\install-columns.ps1
```

一次写入两套列集合到 `wincmd.ini` 的 `[CustomFields]`，在 TC 面板右键 → 自定义列里直接选，或命令框输入对应命令：

| 集合 | 索引 | 命令 | 列 |
|---|---|---|---|
| 仓库信息 | 2 | `cm_SrcCustomView2` | 分支 / 类型 / Remote URL / 仓库根 |
| 仓库信息(完整) | 3 | `cm_SrcCustomView3` | 大小 / 修改日期 / 属性 + 上面四列（等于 full 视图加仓库信息） |

「完整」那套里的 大小/修改日期/属性 用的是 TC 内置 `tc` 插件的字段，字段名是从 TC 自己的「选择插件字段」对话框里读出来的，实测在 TC 11.58 生效：

- `[=tc.size]` → `20,511` / `<DIR>`
- `[=tc.writedate]` → `2026/06/12 21:53`
- `[=tc.attributestr]` → `-a--` / `--h-`

`tc` 插件完整字段名（同一对话框读到的，可用于自己拼列）：
`fullname` `name` `ext` `dosname` `comment` `path` `size` `creationdate` `creationtime`
`writedate` `writetime` `accessdate` `accesstime` `attributes` `attributestr`
`archive` `read only` `hidden` `system` `directory` `compressed` `encrypted`
`versionstring` `versionnr` `file type` `random number` `path length`
`case sensitive name` `case sensitive in folder` `ZoneId` `HostUrl` `ReferrerUrl`

（注意 `attributes` 是数字位掩码，想在列里看 `-a--` 这种字符串要用 `attributestr`。）

- 写之前自动备份 `wincmd.ini.bak-yyyyMMdd-HHmmss`；写完回读校验，不一致自动回滚。
- 保留 ini 原编码（UTF-16LE / UTF-8 / 系统 ANSI 自动识别）。
- 幂等：重复运行只更新同名集合，不会堆重复列。
- **必须先退出 TC**（TC 退出时会整体重写 ini，会把改动覆盖掉），脚本检测到 TC 在跑会直接拒绝。
- `-Only 简版` / `-Only 完整` 只写一套；`-DryRun` 只看会写什么；`-Restore` 从最近备份还原。
- 你原有的列集合不会被改动，脚本只追加/更新自己那几套。

想手工加列：面板上右键列头 → 配置自定义列 → 新建 → 添加列 → 内容插件字段里选 `TCRepoBranch` → `Branch`。

## 依赖

- SVN 需要 `svn.exe`（TortoiseSVN 安装时勾选 command line client tools，或 SlikSVN）。
- 查找顺序：环境变量 `TCREPOBRANCH_SVN` → `PATH` → 常见安装目录（TortoiseSVN / SlikSVN / VisualSVN）。
- Git 不需要 `git.exe`。
- 找不到 `svn.exe` 时 `Branch` 为空，`RepoType` 仍显示 `SVN`，便于区分“没装 svn”和“不是仓库”。

## 性能设计（为什么进一个大目录不会一行一行卡）

两级缓存，把“每个文件各算一遍”压成“每个仓库根算一次”：

1. **目录 → 仓库根**（`g_dirs`）：一次 `GetFileAttributesW` 跳跃逐级向上，命中缓存后是纯内存哈希查找。
2. **仓库根 → 分支/类型/RemoteUrl**（`g_roots`）：一次 `svn info`（Git 则读文件），结果被同一仓库根下所有文件共享。

- **首次命中同步计算**：第一个进来的请求直接把结果算好并缓存，整表一次填满，不会让每一行先闪 `...` 再逐个变值。
  想要旧的“先返回 `...`、后台再算”的行为，设 `TCREPOBRANCH_DELAY=1`。
- **并发去重**：同一个仓库根同时被多个 TC 线程请求时，只有一个线程真正跑 `svn.exe`，其余等待或拿占位值（`g_roots` 内 `busy` 标记 + 条件变量）。
- 单次 `svn.exe` 硬超时 4 秒，超时即终止子进程，避免拖死列表。
- 空结果（非仓库 / svn 失败）5 分钟后允许重试，不会把一次临时故障永久固化。
- 缓存上限 5000 个目录 / 5000 个仓库根，超过则整体清空重建。

实测（本机，`_perf\wc` 一个 SVN 工作副本目录）：

| 场景 | 结果 |
|---|---|
| 单目录 1 个文件 × 4 字段 | 约 90 ms（含一次 `svn info`） |
| 单目录 50 个文件 × 4 字段 | 约 112 ms（`svn info` 只跑 1 次） |
| 50 个文件 × 4 字段 × 8 线程并发 | `svn.exe` 启动 **1** 次（用 `TCREPOBRANCH_TRACE` 计数核实） |

## 诊断开关（环境变量）

- `TCREPOBRANCH_TRACE=<文件路径>`：每次调用 `svn.exe` 各写一行（start/done + 仓库根 + 返回字节数），用来确认真只跑了一次。
- `TCREPOBRANCH_SVN=<svn.exe 全路径>`：绕过 PATH 探测。
- `TCREPOBRANCH_DELAY=1`：恢复“先返回 `...`、后台再算”。

## 编译

```powershell
powershell -ExecutionPolicy Bypass -File .\build.ps1
```

产物在 `dist\`：`TCRepoBranch.wdx`、`TCRepoBranch.wdx64`、`wdxprobe.exe`、`TCRepoBranch-v<版本>.zip`。
需要 CMake + Visual Studio 2019（或更新）的 C++ 工作负载。

## 不加载 TC 时自测

```powershell
dist\wdxprobe.exe dist\TCRepoBranch.wdx64 D:\some\svn\wc\trunk D:\some\git\repo
dist\wdxprobe.exe --stress dist\TCRepoBranch.wdx64 D:\some\svn\wc 8
```

- 第一种：对每个路径打印全部字段在“前台（允许延迟）”和“后台（真实值）”两种调用下的返回码与值。
- 第二种：先串行全表跑一遍，再开 N 个线程并发跑一遍，打印两段耗时；配合 `TCREPOBRANCH_TRACE` 可验证并发下 `svn.exe` 只启动一次。

## 已知限制

- WDX 接口**没有**“点击单元格触发命令”的回调，所以“点分支列跳到 TortoiseSVN Switch”做不到；需要的话另配 TC 按钮 `TortoiseProc.exe /command:switch /path:"%P%N"`。
- SVN 分支识别依赖 `svn info --xml` 的输出；`relative-url` 需要 SVN 1.5+（该节点自 1.5 起就有）。
- 非标准 SVN 布局不做猜测，`Branch` 会退化为相对仓库根的路径。
- 受 SVN 工作副本格式限制，`Branch` / `RemoteUrl` 反映的是**工作副本当前 URL**，执行 `svn switch` 后需刷新（F2）才更新。
- 缓存不感知外部变化：在 TC 里 `switch` 完、插件进程已缓存过该目录时，需 F2 或重启 TC 才刷新。
- 网络路径、压缩包内部、FTP 等虚拟文件系统里没有 `.svn` / `.git`，结果为空。
- `install-columns.ps1` 只写 `[CustomFields]`；若你的 TC 使用自定义 ini 路径（`/i=` 参数）或多个实例，用 `-IniPath` 指定正确文件。

## License

[MIT](LICENSE) © 2027 muddle216
