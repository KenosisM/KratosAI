# 技能 UI 已实现能力清单

> 规则：任何技能 UI/交互/tooltip 改动前必须先读本文件。
> 任何验证通过的新能力，必须在同一轮立刻登记到本文件，否则视为未完成。
> 同一能力已存在时，禁止新写并行实现；只能复用或删除旧实现。
>
> 性能审计修补方案（未实施）见[技能系统性能审计修补方案](技能系统-性能审计修补方案-20261224.md)。

## 1. 数据与注册

| 能力 | 唯一实现 | 证据 |
| --- | --- | --- |
| CommandSet / CommandButton 解析 | `CommandUI.cpp` `CommandSetRegistry` / `CommandButtonData` | `UI.Action`、`UI.Skill`、`UI.Icon`、`UI.SlotN`、`UI.Group`、`UI.OriginalTab` |
| 技能定义解析 | `SkillTypeData.cpp` `SkillTypeRegistry` | `Skill.*` 全字段 |
| 文件名后缀自动补全 | `GeneralUtils::EnsureExtension` | `UI.Icon`/`UI.IconPCX`/`UI.Background`/`UI.Palette`/`UI.Cloak`/`UI.Darken`、`Skill.<Stage>.PreviewSHP`/`PreviewShards`/`PreviewPalette`、`UI.Info.*` SHP 字段；已有后缀原样保留 |
| 分组配置 | `CommandUI.cpp` `SkillGroupRegistry` | `[Group] UI.OverrideOriginal/UI.OriginalTab` |
| 技能状态/生产/充能 | `SkillStatus.cpp` | `StartProduction`、`CanPay`、`Pay`、`GetProduction*`、`EnsureBusinessInitialized`（业务初始化自 `Awake` 迁出至 `OnPut`/`OnUpdate`/授权入口） |
| 单位弹药与装填计时器初始化/修改 | `Status.cpp` `InitTechnoAmmoAndReload` / `SetTechnoAmmo` | 唯一弹药初始化与非开火弹药修改入口（`TechnoStatus::OnPut/OnUpdate`、`SkillStatus::Pay`、`AmmoEffect`、`AmmoTriggerEffect`、`AutoFireAreaWeapon` 共用；兼容 `AircraftClass` `0x41B900` 空 `DecreaseAmmo` 与 `ManualReload=yes` `{-1,-1}` 冻结态） |
| CommandLink 技能传递与原生命令转发 | `SkillStatus::ApplyCommandLink` / `CommandLink::GetExecutors` / `CommandLinkHook.cpp` | 仅 `CommandLink.Enable=Yes` 识别 Link；`Skill.<Stage>.CommandLink.Skill` 按阶段标记；Link 叠加只由 `Cumulative` 决定；CanCast 不额外要求 Link；原生 Attack/Move/AttackMove/Guard/AreaGuard/Stop/Scatter/Deploy 走 `Queue_Mission` / `ClickedEvent` 原版事件；已构建并部署，未实机验证 |

## 2. 面板与布局

| 能力 | 唯一实现 | 证据 |
| --- | --- | --- |
| 面板集合 | `SkillUIManager::Panels/ActivePanels` | `GetPanels()` |
| 面板结构 | `SkillPanel`（Bar+Buttons+Group+Subject） | `SkillUI.h` |
| 全局/选中面板 | `ApplyGroups` / `RebuildActivePanels` | 现有 |
| 图标加载 | `SkillButton::EnsureIcon` | `SkillUI.cpp` |
| 按钮绘制 | `SkillButton::Draw` | 图标、黄框、数量、充能、冷却、生产状态 |
| Bar 绘制 | `SkillBar::Draw` | 2 列、按钮列表 |
| 锚点/堆叠/优先级 | `SkillPanel` / `ButtonPreset` / `GroupPreset` | 现有 |
| tab 可见性 | `OriginalSidebar::LayoutPanels` 中 `tabIndex == ActiveTabIndex` | `c527d5d` |

## 3. Hover 与 Tooltip（已存在，禁止重造）

| 能力 | 唯一实现 | 证据 |
| --- | --- | --- |
| 按钮 hover 状态 | `SkillButton::OnMouseEnter/OnMouseLeave` | 设置/清除 `SkillUIManager::CurrentButton` |
| hover 回退扫描 | `SkillUIManager::RefreshHoverButton` | `WWMouseClass::GetCoords` 扫按钮 |
| tooltip 文本 | `SkillButton::GetTooltipText` | `UI.UIName` CSF -> `UI.Text` -> 技能名 |
| 自定义面板 tooltip | `SkillUIHook.cpp` `0x4AE51E DisplayClass_GetToolTip_SkillUI` | 读 `CurrentButton`，返回文本 |
| tooltip 延迟 | `SkillButton::OnMouseEnter/Leave` 的 `CCToolTip` `SaveTimerDelay/SetTimerDelay(0)` | 现有 |
| tooltip 黄框 | `SkillButton::Draw` 中 `CurrentButton == this` | 黄色 `RGB(240,220,120)` |

**结论：技能本身已有完整的 hover + tooltip 文本 + tooltip 集成。侧栏要做的不是新建 tooltip，而是让侧栏 hover 正确设置 `CurrentButton`。**

## 4. 点击与施法

| 能力 | 唯一实现 | 证据 |
| --- | --- | --- |
| 左键技能 | `SkillButton::Action` -> `SkillUIManager::OnButtonClick` | 现有 |
| 右键技能 | `SkillButton::Action` -> `OnButtonRightClick` | 现有 |
| 目标点击 | `SkillUIHook.cpp` `0x692419` | 目标选择/吞点击 |
| 原生侧栏点击桥 | `OriginalSidebar.cpp` `0x6AAD23` | 当前可工作，但依赖 Cameo slot |
| 技能生产确认 | `SkillUIManager::OnButtonClick` / `ProductionReadySelect` | 现有 |

## 5. 原版侧栏适配（Cameo 耦合）

| 能力 | 实现 | 状态 |
| --- | --- | --- |
| 技能 -> tab/slot 映射 | `OriginalSidebar::Rebuild` / `Tabs` / `SlotAt` | 可复用 |
| Cameo 绘制跳过 | `0x6A9692` | 可保留 |
| 侧栏后绘制 | `0x6A6E98` | 可复用（只作绘制时机） |
| 原生 Cameo 点击 | `0x6AAD23` | 耦合；最终要移除 |
| 原生 tooltip 索引 | `0x6A92E8` | 耦合；当前失败 |
| 原生 DrawText 覆盖 | `0x478E30` | 耦合；当前失败 |
| 原生 tab/scroll | `SidebarClass` | 未验证移除 Cameo 后是否存活 |
| 布局几何 | `LayoutPanels` 用 `StripClass.Location/Bounds/TopRowIndex` | 耦合，待替换 |

## 6. 已知重复实现（必须收口）

```text
hover：
  SkillButton::OnMouseEnter/Leave
  SkillUIManager::RefreshHoverButton
  OriginalSidebar::UpdateHover

tooltip：
  DisplayClass_GetToolTip_SkillUI
  0x6A92E8 + 0x478E30
  CCToolTip Add / Bounds

click：
  SkillButton::Action
  0x6AAD23 relay
  0x692419 HandleClick

坐标：
  SkillButton::Draw 的 SurfaceOffset
  LayoutPanels 的 160 / SidebarOffset
```

## 7. 禁止重造清单

```text
不要新写 tooltip 文本生成
不要新写 hover 状态
不要新写技能点击 Action
不要新写图标加载
不要新写技能生产/充能/冷却
不要用第二套 Rect/Offset 表达同一个按钮位置
```

## 8. 当前未验证事实

```text
CCToolTip::Draw/DrawText 的完整契约
0x478E10 / 0x724B80 的 CurrentToolTip 所有权
GScreen 对 SkillButton 的 hover 派发顺序
移除 AddCameo 后原生 tab/scroll 是否仍存在
```

验证这些之前，不允许新增 hook 或坐标补丁。


## 9. 2026-12-10 侧栏坐标实测（已验证）

用户确认：按钮、黄框、tooltip、点击全部对齐。

实测事实：

```text
SidebarClass::Instance = 0x87F7E8（对象本身，不是指针）
Tabs[0] = SidebarClass + 0x1540
AllowedToDraw = +0x20
Location.X = +0x24
Location.Y = +0x28
```

```text
1366x768:
  SidebarBounds = {1198,158,168,610}
  Location      = {1220,227}
1600x900:
  SidebarBounds = {1432,158,168,742}
  Location      = {1454,227}
```

```text
DSurface::Sidebar = 168 x 屏幕高度（1600x900 时 168x900）
```

绘制与交互的坐标域：

```text
SkillButton::Draw:
  drawX = X - SidebarBounds.X
  drawY = Y

GadgetClass::Clicked / GScreen:
  hitX = X
  hitY = Y
```

不得再引入：

```text
NativeGridOffsetY / +160
Draw 再减 SidebarBounds.Y
Draw 直接使用屏幕 X
```


## 10. 2026-12-10 侧栏滚轮（已验证）

用户确认：鼠标在侧栏滚轮可滚动技能列表，不崩溃。

唯一实现：

```text
0x777991  mov byte ptr [00B73561h],1   ; 7 字节
  hook:
    wParam = ECX()
    鼠标在侧栏 -> ScrollActiveTab(delta > 0 ? -1 : 1)
    ECX = wParam
    写回 00B73561 = 1
    return 0 -> 0x777998 继续 native
```

滚动状态：

```text
OriginalSidebar::TabState::TopRow 是唯一滚动状态
ScrollActiveTab() 更新 TopRow 并 RefreshLayout()
```

禁止：

```text
0x77798D（4 字节，Syringe 5 字节 JMP 会覆盖下一条指令）
再引入第二套 TopRow / strip.TopRowIndex 同步


## 11. 2026-12-10 侧栏布局参数（已验证）

用户确认布局通过。

```text
OriginX = SidebarBounds.X + 20
OriginY = SidebarBounds.Y + 69
RowStep = 50
Rect.Height = VisibleRows() * 50
VisibleRows = clamp((SidebarBounds.Height - 110) / 50, 1, 30)
```

列：

```text
X = OriginX + column * 60 + (column > 0 ? 4 : 0)
Y = OriginY + row * 50
```

滚轮已通过，`TopRow` 唯一状态在 `TabState`。

## 12. 2026-12-10 点击桥解耦（已验证）

用户确认：左键/右键点击技能正常，空白不触发。

```text
0x6AAD23 native click hook
  -> WWMouseClass::GetCoords
  -> OriginalSidebar::HandleClickAt
  -> SkillButton::Action
```

不再读取：

```text
StripClass*
EDI+0x30 slot
SlotAt
```

0x6AAD23 仍只是 native 点击入口；数据源已换成技能按钮自己的 Rect。


## 13. 2026-12-11 技能侧栏激活条件（唯一）

`HijackCommandBar` 已删除，不再有总开关。

唯一激活条件：

```text
任意 Group:
  UI.OverrideOriginal=yes
```

效果：

```text
有 OverrideOriginal 的 Group:
  OriginalSidebar::TakeoverActive() = true
  该 Group 进入原版 Sidebar 接管路径

没有 Group 激活:
  TakeoverActive() = false
  native Cameo 原样
  常规 SkillPanel 仍可独立工作
```

代码：

```text
src/Ext/Skill/OriginalSidebar.cpp  TakeoverActive
src/Ext/Skill/SkillUI.cpp          InitIO（已移除总开关门）
src/Ext/Common/CommonStatus.h      HijackCommandBar 已删除
```

不再使用：

```text
[AudioVisual] HijackCommandBar
```

## 14. 当前 tooltip 状态（未通过，禁止当方案复用）

```text
0x6A92E8 / 0x478E30 仍是 native Cameo 文本劫持
该方案已被用户驳回
技能侧栏激活只由 OverrideOriginal 决定，不代表 tooltip 已解耦
```

已确认但尚未落地的标准路径：

```text
CCToolTip::GetToolTipText(ID)
  -> 0x640450
       -> 0x658770
            -> 0x4AE4F0
                 -> 0x4AE51E
                      -> CurrentButton->GetTooltipText()
```

侧栏要走这条路径，仍需解决：

```text
1. 为侧栏技能按钮建立 CCToolTip 条目（ID 500..900）
2. 原生 Cameo tooltip 的抑制/优先级
```

HTNK 临时测试技能/CommandSet 已从 rulesmodstupid.ini 删除，只保留总开关。


## 15. 2026-12-10 Q/W/E/R 同面板 ready 选择（已验证）

用户确认通过。

```text
Q/W/E/R 按下沿
  activeTab == 对应 tab
  且上一帧 activeTab 已是该 tab
  且 !Targeting && !PlacementMode
  -> ActivePanels 中找 LayoutVisible + Aggregate.TotalReady > 0
  -> OnButtonClick(button)
```

面板切换仍由原生 Q/W/E/R 完成，不新增 native hook。

避免第一下误触发：

```text
lastActiveTab 与当前 ActiveTabIndex 相同才进入 ready 选择
```


## 16. 2026-12-10 技能 tooltip 价格（已验证）

用户确认价格 tooltip 通过。

```text
Skill.Cost=Dynamic       -> ResolveSkillMoneyCost
Skill.Cost.Money=<int>   -> 固定值
```

tooltip 唯一入口：

```text
SkillButton::GetTooltipText()
  -> 基础名称
  -> moneyCost > 0 时追加 "\n$<moneyCost>"
```

动态成本唯一函数：

```text
ResolveSkillMoneyCost(data, owner)
  -> ResolveProductionBuildingType(data 或 NextSkill)
  -> TechnoTypeClass::GetCost()
  -> House Cost*Mult
```

生产扣费同一函数：

```text
StartProduction.TotalCost
CanPay
Pay
```


## 17. 2026-12-10 技能 tooltip 标准 CCToolTip 路径（已验证）

用户确认通过。

唯一实现：

```text
每帧 DrawAfterNativeFooter -> SyncSkillTooltip()
  CurrentButton -> 静态 ToolTip{ ID=500, Text=nullptr, Bounds=按钮 }
  CCToolTip::CurrentToolTip = &tip
  CCToolTip::Process()
    -> Text=null -> GetToolTipText(500)
    -> 0x640450 -> 0x658770 -> 0x4AE4F0 -> 0x4AE51E
    -> CurrentButton->GetTooltipText()
```

删除：

```text
0x6A92E8
0x478E30
NativeTooltipButton
LayoutPanels 里的 CCToolTip Add
```

重点：

```text
CCToolTip 条目不能在 LayoutPanels 注册（低频，hover 不触发）
Cameo 栏 Draw(true) 会跳过 Process，必须在这里显式 CurrentToolTip + Process
```


## 18. 2026-12-11 施法队列与指示线

用户确认队列功能通过。

### Queueable

```text
Skill.Queueable=No   -> 不进入施法队列，保留 caster 重选目标
Skill.Queueable=Yes  -> 目标点击进入 CastQueue
```

入队唯一入口：

```text
SkillCastEvent::EnqueueBatch(queue=true)
  -> SkillStatus::EnqueueCast
```

入队条件：

```text
HasSkill
Queueable
CanCast
QueueLimit 容量
```

禁止：

```text
用 HasPendingCast 拒绝入队
用 ChargeCount/MaxCharges 参与入队容量
```

### 队列容量

```ini
[General]
QueueLimit=5
```

唯一容量来源。队列满后按 `CastQueueCursors` 原地覆盖下一个待执行任务，不是删除队头再 push 到队尾。

### 失败切断

```text
ProcessNext 发现 CanCast 失败
  -> CastQueue.clear()

RequestCast 未被接受
  -> CastQueue.clear()
```

### 指示线

```text
Skill.DrawIndicatorLine=No  默认
Skill.DrawIndicatorLine=Yes 开启

DrawCastQueueLines:
  施法者 -> Pending.Cell -> CastQueue[].Cell
  颜色 RGB(0,255,0)
  绘制层与 DrawRangeCircles 相同
```


## 19. 2026-12-11 目标限制与 Collector

状态：源码实现，待运行时验证。

### Collector

```ini
[Collector]
UI.Group=ProductionBuildings
UI.Collect=Yes
UI.CollectTags=ProductionBuilding
UI.OverrideOriginal=No
```

```ini
[Button]
UI.Tags=ProductionBuilding
UI.CollectPriority=100
```

唯一收集：

```text
NACNST SkillStatus 已拥有技能
  -> CommandButtonRegistry
  -> UI.Tags 匹配
  -> CollectPriority 降序
  -> 同优先级注册顺序
  -> BuildPanelEntries
```

### 目标限制

```ini
Skill.DesignatorRange=
Skill.Designators=
Skill.AnyDesignator=

Skill.InhibitorRange=
Skill.Inhibitors=
Skill.AnyInhibitor=

Skill.Designator.Houses=owner
Skill.Inhibitor.Houses=enemy
Skill.Adjacent=
```

规则：

```text
Skill.Range 不参与
Range 标签存在才启用
Range < 0 直接通过
类型列表空且 Any=No -> 失败
目标格使用 placement 预览来源
Designator/Inhibitor 查 CellSpread 内 Cell Content
Adjacent 用 CanBeBase / BaseUnitArray / BaseStandArray
```

唯一门槛：

```text
RequestCast
ExecuteCast
ForceCast
RequestPlaceProduction
PlaceProductionAt
  -> CanCastByDesignators
```

预览：

```text
CursorNoCast
15 帧缓存
点击强制重算
```


## 20. 2026-12-11 鼠标指针统一收口

唯一入口：

```text
SkillUIManager::Update
  PlacementMode -> 解析目标格 -> PollDesignators -> ResolveCursor
  Targeting    -> 解析目标格 -> PollDesignators -> ResolveCursor
  -> MouseClass::UpdateCursor
```

`PollDesignators` 返回 false 时：

```text
PlacementMode -> CursorNoCast
Targeting     -> CursorNoCast
```

现有光标语义：

```text
Skill.Cursor.InRange      -> 可释放
Skill.Cursor.OutOfRange   -> 射程外
Skill.Cursor.NoCast       -> 禁止释放
```

覆盖来源：

```text
Skill.DesignatorRange
Skill.InhibitorRange
Skill.Adjacent
```

不再新增第二套指针/hover 判定。

点击时仍：

```text
RequestCast / ExecuteCast / ForceCast
RequestPlaceProduction / PlaceProductionAt
  -> CanCastByDesignators(force=true)
```

预览轮询 15 帧缓存；点击强制重算。

证据：

```text
src/Ext/Skill/SkillUI.cpp
  PlacementMode cursor block
  Targeting cursor block
  PollDesignators
  ResolveCursor

src/Ext/Skill/SkillStatus.cpp
  CanCastByDesignators
  CanBeBase / BaseUnitArray / BaseStandArray
```

## 7. 按钮 Info 信息载体

| 能力 | 唯一实现 | 证据 |
| --- | --- | --- |
| 按钮读取来源单位 Info | `InfoEffect::Resolve` | `AttachEffect` 的 Counters / AEStacks / Duration / InitDelay |
| 按钮文本渲染 | `InfoEffect::PrintInfoNumber` | 复用 `PrintTextManager` 与 `InfoEntity` 样式 |
| 按钮 Info 进度条 | `PrintTextManager::Print` 的 `SHPDrawStyle::PROGRESS` 分支 | `InfoData` 的 `Mode=Image` 设 `UseSHP` + `PROGRESS`，按钮走同一个 `PrintInfoNumber`，不另写进度条 |
| 按钮时间比例 | `SkillButton::Draw` 的 `DrawButtonClock` | 复用面板 gclock，总时长来自 `AttachEffectScript::GetDurationTotal` |
| 按钮 Info 配置 | `CommandButtonData::Info` | `UI.Info.*`，按钮自己持有，不要求来源单位有同名 AE |

`UI.Info.Duration` 只画 gclock 总比例；`UI.Info.Counter/Stack/InitDelay` 走 Info 文本/SHP。世界内 Info 与按钮 Info 共用 `InfoEffect::Resolve`，禁止新增第二套 AE 遍历。

## 8. 2026-12-15 新标签与权限

| 能力 | 唯一实现 | 证据 |
| --- | --- | --- |
| 非当前玩家单位的只读技能面板 | `CommandSetData::RevealToAll` | `UI.RevealToAll`；本地收集走 `IsLocalPanelUnit` / `UnitMatchesSet` / `UnitMatchesPanelSets`，全局面板仍只收当前玩家单位 |
| 只读按钮的 owner 操作限制 | `SkillAggregate::OwnerCanCast` | `BuildButtonAggregate` 只由当前玩家贡献置位；`SkillButton::CastDisabled` 要求 `CanCast && OwnerCanCast` |
| owner-only 施法/生产/自动施法操作 | `SkillUIManager::OnButtonClick` / `OnButtonRightClick` | 只从 `ButtonUnits` 中保留 `IsPanelUnit` 的 owner 单位后再执行 |
| AI 强制自动施法 | `SkillTypeData::AutoCastForAI` | `Skill.AutoCastForAI`；`MakeRuntime` 对非人类控制者强制开启；`SetAutoCastEnabled` 接受该路径 |
| AI 自动施法范围 | `SkillStatus::ProcessAutoCast` | `AutoCastForAI` 的 AI 持有者使用 `Skill.Range`，不采用 `Skill.AutoCast.Range` |

`UI.RevealToAll` 是 **CommandSet 标签**，不是 CommandButton 标签；写在全局面板上不生效，因为全局面板仍只收当前玩家单位。非当前玩家单位的面板只能显示、hover 和读取倒计时/充能/生产状态，不能施法、不能右键切自动施法、不能下生产订单。

`Skill.AutoCastForAI` 只在技能持有者的 `Owner->IsControlledByHuman()` 为 false 时生效；人类玩家单位即使写了该标签，也仍按普通 `Skill.AutoCast` / `Skill.AutoCast.DefaultEnabled` 规则。默认关闭。

状态：已实现并构建部署；游戏内回归用例见本节标签说明与测试记录。

## 9. 2026-12-20 CommandLink 指令链与原生指令转发

完整配置说明见[CommandLink 全标签说明书](CommandLink-全标签说明书.md)。

| 能力 | 唯一实现 | 证据 |
| --- | --- | --- |
| CommandLink 链路组件与查询 | `CommandLinkEffect` / `CommandLink::GetExecutors` / `CommandLinkData` | AE 宿主=控制器 A，`pSource`=执行者 B；只有 `CommandLink.Enable=Yes` 的 AE 是 Link；Link 存在即筛选；Link 叠加与去重只走 AE 的 `Cumulative`，`GetExecutors` 不按 B 二次去重 |
| CommandLink 技能绑定 | `SkillStageData::CommandLinkSkill` | `Skill.<Stage>.CommandLink.Skill`；仅 A 的 `Skill.Type=Target` 且该阶段键非空时在该阶段转发 B 的目标技能 |
| CommandLink 技能传递 | `SkillStatus::ApplyCommandLink` | 每个阶段开始时按该阶段的 `CommandLinkSkill` 构造结构化 `CommandLink::Command`，逐个有效 Link 调用 B 的 `RequestCast`；不按 B 去重；不新增同步事件，不使用 `ForceCast` |
| CommandLink 按命令同步开关 | `CommandLinkData::Sync*` / `CommandLink::Endpoint` | `CommandLink.SyncSkill/SyncAttack/SyncMove/SyncAttackMove/SyncGuard/SyncAreaGuard/SyncStop/SyncScatter/SyncDeploy`，默认 Yes；每个 Link 实例独立；No 时只跳过该命令 |
| 原生 Attack/Move/AttackMove/Guard/AreaGuard 转发 | `CommandLinkHook.cpp` 0x646E90 `Queue_Mission` hook | 只在本地玩家发令且 A 为控制器时，向全部有效 B 追加同 House/Whom/Mission/Target/Destination 的 MEGAMISSION 事件；不按选中集、队列内容或 B 身份额外去重；保留 A 自身事件槽；AttackMove 最终 mission 和目标语义原样传递 |
| 原生 Stop/Scatter/Deploy 转发 | `CommandLinkHook.cpp` 0x6FFE00 `ClickedEvent` hook | 只在本地玩家发令且 A 为控制器时，在抑制 guard 内调用 B 的 `ClickedEvent(NetworkEvents::Idle/Scatter/Deploy)`，由原版构造对应 EventClass 并加入 `EventClass::OutList`；不按选中集或事件队列额外去重；planning 时不转发 |
| 原生 B 有效性/能力检查 | 原版 `Can_Player_Move` / `Can_Player_Fire` | Move 查 Move，Attack 查 Fire，AttackMove 要求 FootClass 且 Move/Fire 至少一项，Guard/AreaGuard/Stop/Scatter/Deploy 查 Move 或 Fire 至少一项；不新写能力规则，不修改 YRpp |
| 原生转发抑制 | `src/Ext/Common/CommandLinkNative.h` | 只在 Kratos 内部 `SkillStatus` 靠近目标与 `Stand` 中继的 `ClickedMission`/`ClickedEvent` 外围加 RAII guard，避免内部命令被当作玩家原生命令 |

状态：已构建并部署到三个目标目录；尚未进入游戏实机验证。运行时验收清单：

```text
Skill.Windup / Skill.Channel / Skill.Cast 三段都能读取并执行 CommandLink.Skill
Skill.Cast.CommandLink.Skill 仍可用；不再只有 Cast
CommandLink.Sync* 默认全部 Yes；每个 Link 可独立关闭某个命令
同源叠加与去重只由 Cumulative 决定；Cumulative=Attacker 下不同 B 并存
A 的 CanCast 不自动要求 Link；可用性由 Skill 自己的条件控制
B 死亡或 Link 移除：后续命令跳过该 B
B 不 READY/目标不合法：静默跳过，不播放 B 失败反馈
新格式存档/读档后多条 Link 恢复；旧原型存档兼容未处理、未实机验证
原生 Attack/Move/AttackMove/Guard/AreaGuard/Stop/Scatter/Deploy：A 为本地玩家控制器时，每个有效 B 收到对应的原版事件；A 继续收到自身原事件
B 的转发事件在 A 自身事件之前入队；同帧执行顺序未实机验证
B 是否允许被选中由 B 的 Selectable 配置决定；CommandLink 不再按选中集过滤
B 失效/无能力/Limbo：跳过；AttackMove 由原版 RespondMegaEventMission 按 B 的能力转换
planning 下四种原生命令均不触发 CommandLink 转发，并保留原版拒绝/计划路径（未覆盖，未实机验证）
Kratos 技能靠近目标与 Stand 中继不触发 CommandLink 原生转发
原生转发与既有 Kratos hook、多客户端、队列满载的共存未实机验证
```
