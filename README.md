# AC8 合作模组适配

**新对话请先读 [AC8 项目交接与待办](../docs/ac8-handoff.md)**，包含最新实测结论、双端验收清单、日志路径和重建命令。

当前交付为 [Steam 双人飞行测试版 v0.4.0](dist/AC8CoopSteamFlight-v0.4.0.zip) 与 [只读探针 v4.1](dist/AC8CoopProbe-v4.1.zip)。
新版 F6 面板可折叠、拖动和缩放。查看离线预览 [未入房](reports/panel-solo.png)、[好友列表](reports/panel-friends.png)、[双人机库](reports/panel-hangar-v040.png)、[双人飞行](reports/panel-flight-v040.png)。
先看 [Build 27079173 单人实测和 v0.3.1](../docs/ac8-mission024.md)。
新版有房主身份、蓝绿标记和返航区判定预览，尚未禁止客机生成僚机或拦截原版补给。
旧构建有 v2 探针与本地模型显示实测记录。更新后的 v4 已在 Mission024 取得 107 条完整飞机姿态，v0.3.2 已有双端收发记录，机体显示仍待验证。
原有 `mod/` 中的 AC7 源码未修改。

已检查本机 `G:\SteamLibrary\steamapps\common\ACE COMBAT 8`。
最新构建指纹和静态检查结果见 [本机报告](reports/build-27079173.json)，
技术判断及开发顺序见 [移植评估](../docs/ac8-port-assessment.md)。
首版已在游戏中运行，取得 280 条飞机记录，并发现枚举回调和俯仰角字段的兼容问题。
v2 已通过游戏内复验：100 条完整飞机记录，零枚举错误。
v0.3.2 已通过 [本机 Steam 建房验证](reports/steam-host-20261216-210710.json)。下一步按 [联机说明](steamflight/README.zh-CN.md)验证 v0.4.0 同任务出击和近距离飞机显示。双方需更新，旧版房间不兼容。

## 探针工具

使用安装目录中现有的 UE4SS。无需替换任何加载器 DLL，也无需修改 `mods.txt`。

1. 退出游戏。
2. 将本目录下 `ue4ss\AC8CoopProbe` **整个文件夹**复制到：

   ```text
   G:\SteamLibrary\steamapps\common\ACE COMBAT 8\Game\Binaries\Win64\ue4ss\Mods\
   ```

   完成后应存在：

   ```text
   ue4ss\Mods\AC8CoopProbe\enabled.txt
   ue4ss\Mods\AC8CoopProbe\Scripts\main.lua
   ```

3. 按当前已能加载 UE4SS 的正常方式启动游戏，进入带僚机和返航线的单人任务，飞行至少 45 秒，让僚机入镜并进入返航区域，再返回菜单。
   返回菜单后停留约 10 秒，以采集网络对象在任务退出后的状态。
4. 日志位于新安装的 `AC8CoopProbe\probe-日期-时间.jsonl`。完成后告知已运行，即可继续读取和分析这个本机文件。

探针每秒最多采集一次，累计 600 次本机飞机采样或达到 8 MiB 时停止。未找到飞机时不消耗采样次数。每次启动创建带时间的日志。
它读取类元数据和当前玩家对象，不生成飞机、不更改游戏属性、不建立网络连接。
若读取某个可选接口失败，日志中会出现 `read_error`；核心采集失败会记录 `fatal` 并停止。
Lua 异常保护不能保证拦截原生引擎访问错误，实际兼容性仍需这次游戏内验证。

停止加载：关闭游戏后移走新建的 `AC8CoopProbe` 文件夹，或删除其中的 `enabled.txt`。

## 采集内容

- `class` / `property` / `function`：候选玩家、网络、合作模式类的反射信息。
- `schema_summary`：成员数量与是否完整；数量为零与读取失败是不同结果。
- `network_inventory` / `network_instance`：候选网络对象的实例、Outer，以及管理器的 `NetworkObject` 引用。
- `missing_class`：本次查询未找到的类；不等于该功能不存在。
- `poll` / `context`：采集次数、控制器、关卡、Pawn 和网络驱动的观察值。
- `sample`：本地受控 Pawn 的坐标、旋转、速度、存活状态和游戏时间，接口不可用时省略字段。
- `read_error` / `fatal` / `end`：缺失接口、采集失败或正常达到采集上限。

v2 的 `sample` 只记录通过 `IsA(LivePlayerPlane)` 检查的本地受控 Pawn；
过场或回放状态仍需进一步识别，不应直接用于联机。
坐标保留引擎原始值。单位、原点、精度和回放过滤规则尚未实测。
`NetDriver` 为空也不单独证明当前是离线模式。

## 重跑静态检查

需要 Python 3.10 或更高版本，不需要第三方包。在项目根目录执行：

```powershell
python ac8/tools/inspect_build.py 'G:\SteamLibrary\steamapps\common\ACE COMBAT 8' --output ac8/reports/current-build.json
```

工具只以读取方式打开游戏文件，报告必须写在游戏目录以外。
输出 SHA-256、PE 元数据、普通/延迟导入 DLL、候选名称以及现有 UE4SS 日志中的引擎版本线索。
候选名称的 `string_rva` 是**字符串地址**，不可用作函数地址。
这些结果只描述提供的本地构建，不认证安装来源，也不代表其他构建兼容。

## 开发验证

离线测试使用 Python 的 `unittest` 与 Lua 5.4（Lupa 2.6），模拟对象生命周期、读取失败和采集上限。

```powershell
python -m pip install --target ac8/.devtools lupa==2.6
python -m unittest discover -s ac8/tests -v
```

当前 47 项 Python/Lua 测试、原生协议测试、模拟 Steam 的原生集成测试通过。仅重建探针可执行 `python ac8/tools/package_probe.py`。
涉及 v0.3 的测试需要先按 [重建说明](../docs/ac8-steam-flight.md) 编译原生测试程序。
静态检查、v2 探针和 v0.1 的本机显示已验证；真实 Steam 联机仍待测试。

检查新日志的完整性：

```powershell
python ac8/tools/check_probe.py '完整的probe日志路径.jsonl'
```

非零退出码表示枚举不完整、姿态字段缺失、缺少核心类摘要、未取得飞机样本或出现 fatal。

UE4SS API 参考：
[UStruct](https://docs.ue4ss.com/lua-api/classes/ustruct.html)、
[UObject](https://docs.ue4ss.com/lua-api/classes/uobject.html)。
调度方式也参考了本机现有 `AC8CockpitFOV` 脚本所用的 `LoopInGameThreadAfterFrames`。
