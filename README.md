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

## 配置自定义列（手工操作，全步骤）

插件装好之后，列需要你自己在 TC 里加——**本仓库不改动你的 `wincmd.ini`**，所有值都写在下面，照着填即可。

想直接跳到结果：`cm_SrcCustomView2`（仓库信息）、`cm_SrcCustomView3`（仓库信息(完整)）。这两套是写好之后的成品样子，作为参照。

### 步骤

1. 在文件列表**列头**上右键 → `Configure this custom columns view...`（改当前视图）
   或者 `Configure custom columns...`（打开统一管理界面，可以新建/改名/删除多套）。
2. 在对话框里**新建**一套（`Add`），先把标题改掉（`Titles` 那一行，例如 `仓库信息`）——标题决定它在列头右键菜单里叫什么。
3. 点 `Add column` 逐列添加。每一列三样东西：
   - **字段**：点该列右侧的 `[+]` → 弹出 `Choose plugin property` → 左栏选插件（`tcrepobranch` 或 `tc`）→ 右栏选字段名；
   - **列标题**：直接双击列头文字改；
   - **宽度**：拖列边界，或在宽度框里填数字（负数 = 右对齐）。
4. 加完确定，回到面板切到这套视图。

### 参数取值（照抄即可）

**套 A「仓库信息」**（4 列，纯本插件）

| 顺序 | 字段 | 列标题 | 宽度 |
|---|---|---|---|
| 1 | `[=tcrepobranch.Branch]` | 分支 | 90 |
| 2 | `[=tcrepobranch.RepoType]` | 类型 | 60 |
| 3 | `[=tcrepobranch.RemoteUrl]` | Remote URL | 220 |
| 4 | `[=tcrepobranch.RepoRoot]` | 仓库根 | 200 |

**套 B「仓库信息(完整)」**（7 列 = full 视图三列 + 上面四列）

| 顺序 | 字段 | 列标题 | 宽度 |
|---|---|---|---|
| 1 | `[=tc.size]` | 大小 | 80 |
| 2 | `[=tc.writedate]` | 修改日期 | 80 |
| 3 | `[=tc.attributestr]` | 属性 | 60 |
| 4 | `[=tcrepobranch.Branch]` | 分支 | 90 |
| 5 | `[=tcrepobranch.RepoType]` | 类型 | 60 |
| 6 | `[=tcrepobranch.RemoteUrl]` | Remote URL | 220 |
| 7 | `[=tcrepobranch.RepoRoot]` | 仓库根 | 200 |

> `tc.*` 是本插件之外 TC 自带的内容插件 `tc`，不用安装。上面三个 `tc` 字段名是在 TC 11.58 的 `Choose plugin property` 对话框里读到的，并已实测出值：`tc.size` → `20,511` / `<DIR>`，`tc.writedate` → `2026/06/12 21:53`，`tc.attributestr` → `-a--` / `--h-`。
> 注意 `tc.attributes` 是数字掩码，想看 `-a--` 这种字符串必须用 `attributestr`。

### 这些值写在 ini 的哪里（想核对/备份时用）

同一套列的四个键在 `wincmd.ini` 的 `[CustomFields]` 段，编号 N 从 1 起：

```
Titles    = 套A名|套B名
HeadersN  = 列标题，用字面 \n 分隔
ContentsN = [=插件.字段]，用字面 \n 分隔，顺序与 HeadersN 一一对应
WidthsN   = 比 ContentsN 多前两个数（名称、扩展名两个固定列），负数 = 右对齐
OptionsN  = -1|1      （第一位：对齐方式 -1 = 默认；第二位：1 = 显示水平滚动条）
```

`tc` 插件完整字段名（同一对话框读到的，可用于自己拼列）：
`fullname` `name` `ext` `dosname` `comment` `path` `size` `creationdate` `creationtime`
`writedate` `writetime` `accessdate` `accesstime` `attributes` `attributestr`
`archive` `read only` `hidden` `system` `directory` `compressed` `encrypted`
`versionstring` `versionnr` `file type` `random number` `path length`
`case sensitive name` `case sensitive in folder` `ZoneId` `HostUrl` `ReferrerUrl`

### 关于 `install-columns.ps1`

仓库里那个脚本会**直接改写 `wincmd.ini`** 来批量建列（带备份、回读校验、退出 TC 才写）。它能用，但是侵入式做法：绕过 TC 自己的写入逻辑，TC 版本升级换了格式就得跟着改，出错时你得从备份回滚。

**现在不推荐使用**，以上手工步骤 + 参数表才是主路径。脚本保留在仓库里仅供参考。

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
- 缓存上限 20000 个目录（`kMaxDirs`），超过则整体清空重建。

> 缓存的存储位置、键的规范化、锁的种类、失效规则见下文「缓存存储设计」。

实测（本机，`_perf\wc` 一个 SVN 工作副本目录）：

| 场景 | 结果 |
|---|---|
| 单目录 1 个文件 × 4 字段 | 约 90 ms（含一次 `svn info`） |
| 单目录 50 个文件 × 4 字段 | 约 112 ms（`svn info` 只跑 1 次） |
| 50 个文件 × 4 字段 × 8 线程并发 | `svn.exe` 启动 **1** 次（用 `TCREPOBRANCH_TRACE` 计数核实） |

## 缓存存储设计

### 现状（代码实际做法）

**存在哪：** 进程内堆内存，插件 DLL 里的函数内 `static` 变量——

- `Dirs()`：`static std::unordered_map<std::wstring, DirMark>`，key = `ToLower(目录全路径)`，value = `{kind, root, stamp}`（`root` 是宽字符串副本）。
- `Roots()`：`static std::unordered_map<std::wstring, RootEntry>`，key = `ToLower(仓库根)`，value = `{kind, root, branch, remoteUrl, busy, stamp}`。

不落盘、不跨进程、不跨 32/64 位；TC 进程退出即丢，下次开 TC 全部重算。

**锁：** 一把全局**非递归独占互斥锁**（`static std::mutex`，`Mu()`），所有线程在“查表/写表”上串行；临界区只覆盖哈希查找与插入，`svn`/读文件的系统调用都在锁外。等别人算完用 `static std::condition_variable`（`Cv()`）+ `std::unique_lock`，`wait_for` 最多 8 s、重试 3 次。没有读写锁、没有分片。

**失效：** `stamp` = `GetTickCount64()`；空结果 300 s 后可重算；`busy` 超 60 s 视为遗弃；`kMaxDirs` = 20000 超限整体清空。

### 已知的缺口（都能改进）

1. **逐级向上是每次冷路径都重走**：`DetectRepo()` 从当前目录一层层 `GetFileAttributesW` 到根。缓存只省了“问过的目录”，没省“新目录要走完深度”。
2. **没有逐级继承**：子目录若自己没有 `.svn`/`.git`，结果必然等于父目录，本可直接继承父的缓存。
3. **没有持久化**：每次开 TC 每个仓库根都要重跑一次 `svn info`。
4. **没有读写锁/分片**：8 线程时所有查表串行。
5. `DirMark` 存了 `root` 字符串副本，目录多时内存翻倍（可只存 rootId）。

### 建议的目标结构

```
L0  dir  -> { rootId | NONE, stamp }          // 继承式，只存 id 不存串
L1  root -> { kind, branch, remoteUrl, stamp } // 每个仓库根一份
L2  (可选) 磁盘快照：%LOCALAPPDATA%\TCRepoBranch\cache.bin
```

**继承式解析**（替代逐级向上）：

```
Mark(dir):
    key = Normalize(dir)
    命中 -> 返回
    own = 只看自己这一层有没有 .svn / .git      // 最多 2 次 syscall
    if own: mark = 自己
    else:   mark = Mark(ParentDir(key))         // 父已缓存则 O(1)
    写入 map[key] = mark
```

冷启动 N 个目录、深度 d：成本 N×2 次 syscall（每目录问一次），而不是 N×d；热路径仍是 1 次哈希。**注意必须保留“先看自己这一层”**——Git 允许嵌套仓库/submodule，跳过自检会把子仓库错认成父仓库。

**键规范化（容易漏的一环）**：`\\?\` 长路径前缀、UNC、8.3 短名、`subst` 盘符、junction/symlink、大小写、末尾分隔符、`C:` 与 `C:\` 都应收敛成同一个 key。

**并发方案对比**

| 方案 | 适用 | 风险 | 门槛 |
|---|---|---|---|
| 单 mutex（现状） | 单线程 / 低并发 | 高并发下查表串行 | 无 |
| 分片 mutex（按 key 哈希 N 桶） | 中等并发 | 跨片一致性要自己保证 | 低 |
| 读写锁（`shared_mutex` / SRWLOCK） | 读多写少（本场景典型） | 计算期间的写升级 | 低 |
| 每个仓库根一把锁 | 极高并发 | 锁表管理、死锁 | 中 |

**持久化方案对比**

| 方案 | 落点 | 失效依据 | 风险 |
|---|---|---|---|
| 不持久化（现状） | — | — | 每次开 TC 每根一次 `svn info` |
| 单文件快照 | `%LOCALAPPDATA%\TCRepoBranch\cache.bin` | 文件头存 DLL 版本 + 每条存根上 `.svn`/`.git` 的 mtime + 全局 TTL | 写坏要靠临时文件 + 原子替换 |
| 每根一文件 | 同上，按路径哈希命名 | 同上 | 小文件多 |
| 写进 TC 的 ini | `wincmd.ini` | 同上 | 侵入 TC 配置，不建议 |

**淘汰策略**：整体清空（现状，简单但会抖动）/ LRU / 后台按 TTL 清扫。

**观测**：trace 里应分别计数 `own-probe`、`inherit-hit`、`root-compute`，才能证明“每目录只问一次、每根只算一次”。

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
