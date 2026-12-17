# AC8CoopProbe v4.1

这是 AC8 合作模组开发的接口探针，**不是可联机的合作模组**。

关闭游戏后，把 `AC8CoopProbe` 整个文件夹放进：

```text
G:\SteamLibrary\steamapps\common\ACE COMBAT 8\Game\Binaries\Win64\ue4ss\Mods\
```

最终结构应是 `Mods\AC8CoopProbe\Scripts\main.lua` 和 `Mods\AC8CoopProbe\enabled.txt`。
使用现有 UE4SS 和正常的模组启动方式，无需替换加载器 DLL。

启动游戏，选择带僚机和返航线的单人任务，飞行至少 45 秒。让僚机出现在视野内，再从区域外飞进返航区，能完成一次补给更好。最后返回菜单。
返回菜单后停留约 10 秒。已有 v3 或 v4 时只需在游戏关闭后覆盖 `AC8CoopProbe\Scripts\main.lua`，保留原日志。
本文件旁会出现 `probe-日期-时间.jsonl`，供下一步适配分析。
每秒最多采集一次。菜单等待不消耗飞机采样次数，累计 600 次本地受控飞机采样或日志达到 8 MiB 后停止。游戏运行中不会联网、生成飞机或修改游戏属性。

v4 在控制器没有给出本地飞机时，还会直接查找任务中的本地受控飞机。新增僚机管理器列表、角色分类、动画机标志及返航区成员检测，保留原版重叠检测供对照。
v4.1 增加弱引用读取和逐项诊断，`wingman_list` 分开报告列表长度和成功解析的条目数。尚未实测 v4.1。已有 v4 飞行日志时可以直接开始双人测试。
进入任务后，UE4SS 日志出现 `[AC8CoopProbe] Local plane found` 表示开始采到飞机，采样文件中包含 `sample` 记录。
不需要好友或联机模组。没有相关对象或未观察到重叠时，不能据此判定该关没有补给。
`fatal` 表示探针已因采集错误停止；
可选接口不可用会记录 `read_error`。Lua 异常保护不等于原生引擎崩溃保护。

卸载：退出游戏后移走本文件夹，或删除本文件夹中的 `enabled.txt`。
