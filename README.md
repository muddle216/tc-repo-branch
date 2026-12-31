# TCRepoBranch

Total Commander 内容插件（WDX）：在文件列表里加自定义列，显示某个文件/目录属于哪个 **SVN 分支**或 **Git 分支**。

- 插件名（TC 插件列表里显示的名字）：`TCRepoBranch`
- 插件文件：`TCRepoBranch.wdx`（32 位）/ `TCRepoBranch.wdx64`（64 位）
- 自定义列里显示为 `TCRepoBranch.Branch`、`TCRepoBranch.RepoType`、`TCRepoBranch.RepoRoot`

## 提供的字段

| 字段 | 含义 | 示例 |
|---|---|---|
| `Branch` | 当前所处分支 | `trunk`、`1.2.x`、`feature/login`、`(a1b2c3d detached)` |
| `RepoType` | 仓库类型 | `SVN` / `Git` |
| `RepoRoot` | 工作副本根目录绝对路径 | `D:\work\proj` |

不是 SVN/Git 工作副本的条目，三列都为空。

## 判定规则

1. 从条目所在目录开始**逐级向上**找 `.svn` 或 `.git`，先碰到谁算谁（嵌套仓库＝最近的那个赢）。
2. **Git**：直接读 `<repo>\.git\HEAD`，不启动 git.exe。
   - `ref: refs/heads/<name>` → 分支名
   - 分离头指针 → `(前7位sha detached)`
   - `.git` 是文件（worktree / submodule，内容为 `gitdir: ...`）时，顺着 gitdir 读 HEAD
3. **SVN**：对工作副本根执行一次 `svn info --xml`，取 `relative-url`：
   - `^/trunk` → `trunk`
   - `^/branches/x`、`^/tags/v1` → `x`、`v1`
   - 非标准布局 → 若路径里能按整段找到 `trunk`/`branches`/`tags` 就用它，否则显示相对仓库根的路径（不猜、不编）

## 安装

### 方式 0：下载 Release 里的 zip
在 [Releases](https://github.com/muddle216/tc-repo-branch/releases) 下载 `TCRepoBranch-v*.zip`，用 TC 打开它双击安装即可（内含 32/64 位 DLL 与 `pluginst.inf`）。自己从源码编译见下文“编译”。

### 方式 A：TC 内置安装器（推荐）
1. 用 TC 打开 `dist\TCRepoBranch.zip`，双击 → 按提示安装（前提：配置 → 选项 → 打包程序里勾选“将压缩包当作目录处理”）。
2. 配置 → 选项 → 插件 → 内容插件，确认列表里出现 `TCRepoBranch`。

### 方式 B：手工注册
1. 把 `TCRepoBranch.wdx` 和 `TCRepoBranch.wdx64` 放进同一个目录（如 `D:\Program Files\totalcmd\Plugins\wdx\TCRepoBranch\`）。
2. TC：配置 → 选项 → 插件 → 内容插件 → 配置 → 添加，选中 `TCRepoBranch.wdx`。
3. 64 位 TC 会自动找同目录下改名加 `64` 的那个文件，无需再添加一次。

### 加一列
面板上右键列头 → 配置自定义列 → 新建 → 添加列 → 内容插件字段里选 `TCRepoBranch` → `Branch`。
建议只对目录视图或常用目录启用，见下面的性能说明。

## 依赖

- SVN 需要 `svn.exe`（TortoiseSVN 安装时勾选 command line client tools，或 SlikSVN）。
- 查找顺序：环境变量 `TCREPOBRANCH_SVN` → `PATH` → 常见安装目录（TortoiseSVN / SlikSVN / VisualSVN）。
- Git 不需要 `git.exe`。
- 找不到 `svn.exe` 时 `Branch` 为空，`RepoType` 仍显示 `SVN`，便于区分“没装 svn”和“不是仓库”。

## 性能设计

- 结果按**目录**缓存（不按文件），同一目录下的成百上千个文件只算一次。
- 未命中缓存且 TC 允许后台提取时，前台先返回 `...` 并回 `ft_delayed`，真正的 `svn info` 在 TC 的后台线程里跑，列表不卡。
- 单次 `svn.exe` 调用硬超时 4 秒，超时即终止子进程，避免拖死列表。
- 空结果（非仓库 / svn 失败）5 分钟后允许重试，不会把一次临时故障永久固化。
- 缓存上限 5000 个目录，超过则整体清空重建。

## 编译

```powershell
powershell -ExecutionPolicy Bypass -File .\build.ps1
```

产物在 `dist\`：`TCRepoBranch.wdx`、`TCRepoBranch.wdx64`、`wdxprobe.exe`、`TCRepoBranch.zip`。
需要 CMake + Visual Studio 2019（或更新）的 C++ 工作负载。

## 不加载 TC 时自测

```powershell
dist\wdxprobe.exe dist\TCRepoBranch.wdx64 D:\some\svn\wc\trunk D:\some\git\repo
```

会对每个路径打印三个字段在“前台（允许延迟）”和“后台（真实值）”两种调用下的返回码与值，用来确认插件行为，不必真的装进 TC。

## 已知限制

- WDX 接口**没有**“点击单元格触发命令”的回调，所以“点分支列跳到 TortoiseSVN Switch”做不到；需要的话另配 TC 按钮 `TortoiseProc.exe /command:switch /path:"%P%N"`。
- SVN 分支识别依赖 `svn info --xml` 的输出；`relative-url` 需要 SVN 1.5+（该节点自 1.5 起就有）。
- 非标准 SVN 布局不做猜测，`Branch` 会退化为相对仓库根的路径。
- 受 SVN 工作副本格式限制，`Branch` 反映的是**工作副本当前 URL**，执行 `svn switch` 后需刷新（F2）才更新。
- 网络路径、压缩包内部、FTP 等虚拟文件系统里没有 `.svn` / `.git`，结果为空。

## License

[MIT](LICENSE) © 2027 muddle216
