# CommandLink 全标签说明书

## 阅读约定

本手册只说明 CommandLink 的关系、挂载、技能路径和原生命令路径。通用的 Skill 标签（`Skill.Type`、`Skill.Target.*`、`Skill.Cast.*` 等）见[技能系统与 UI 配置手册](技能系统+UI-全标签说明书.md)。

本手册统一使用下面的缩写：

```text
A = 控制器，CommandLink 的 AE 宿主
B = 执行者，CommandLink 的 AE 来源
Link = 一个启用了 CommandLink 的 AE 实例
```

方向固定为：

```text
AE 宿主 pObject = 控制器 A
AE 来源 pSource = 执行者 B
```

CommandLink 只表达“A 已连接 B”。挂载条件决定哪些 A 与 B 建立关系；A 身上所有有效 Link 都是执行者候选，**不存在 Channel 或其他二次筛选键**。

每条配置统一写成：

```text
键=默认值 ; 作用；其他可用值：值=含义；值=含义
```

## 目录

1. 概念与方向
2. AE：CommandLink
   - 2.1 启用标记
   - 2.2 端点与挂载规则
   - 2.3 多 Link 并存与去重
   - 2.4 通用 AE 字段
   - 2.5 同步开关
3. 用 Broadcast 挂载 CommandLink
4. Skill 路径
   - 4.1 技能标签
   - 4.2 A 的技能可用性
   - 4.3 阶段执行
   - 4.4 B 的目标技能预检
   - 4.5 失败行为与范围
5. 原生命令路径
   - 5.1 支持的命令
   - 5.2 A 的触发条件
   - 5.3 事件转发
   - 5.4 B 的资格检查
   - 5.5 队列与同步
   - 5.6 不支持的路径
6. 生命周期、有效性与 UI
7. 示例
   - 7.1 GHOST 引导核弹
   - 7.2 angrymob 原生 Attack / Move / Stop
8. 常见错误
9. 快速索引
10. 当前状态与未验证项

## 一、概念与方向

CommandLink 是写在普通 AE 段里的**关系组件**。它不是技能，不是原生命令，也不是技能或命令的过滤器。

```text
A 的能力决定要发什么命令
B 自己的能力决定能不能执行
Link 只决定 A 与 B 是否相连
```

同一个 Link 同时参与两种执行路径：

```text
Skill 路径：
  A 的 Skill.Type=Target 技能通过对应阶段的 Skill.<Stage>.CommandLink.Skill 指定 B 的技能

原生命令路径：
  玩家直接对 A 使用原生 Attack / Move / AttackMove / Stop
  A 的有效 Link 执行者收到同一原生命令
```

Link 不区分“技能用 Link”和“原生命令用 Link”，也没有 mode 字段。B 若不能执行某条路径，会由该路径自身的技能或原版能力检查跳过。

## 二、AE：CommandLink

### 2.1 启用标记

CommandLink 唯一启用标记是：

```ini
CommandLink.Enable=No ; 本 AE 段是否作为 CommandLink；其他可用值：Yes=启用为 CommandLink；No 或不写=按普通 AE 处理，不是 Link
```

规则：

```text
只有显式写 CommandLink.Enable=Yes 的 AE 段才会产生 CommandLinkEffect
没有该键时 CommandLinkData 的 Enable 为 false；该 AE 段不会被当作 Link
CommandLink.Enable 只负责识别效果类别，不参与选择 A、选择 B、选择命令类型
```

### 2.2 端点与挂载规则

端点直接来自 AE 的两个参数：

```text
pObject / AE 宿主 = 控制器 A
pSource / AE 来源 = 执行者 B
```

挂载时必须满足：

```text
A 必须是 Techno；宿主是 Bullet、Anim 或其他非 Techno 对象时 Link 不生效
B 必须是 Techno，或是能解析到 Techno 的来源：
  直接传入 Techno -> 使用该 Techno
  传入 Bullet -> 使用 Bullet 的 owner
  其他来源 -> AttachEffect::Attach 拒绝
解析后的 B 与 A 是同一个对象 -> 自链，拒绝
CommandLink 不做 WhoIsShooter 的载具重定向，pSource 保持为 B
```

常见挂载方式是由 B 身上的 Broadcast 搜索 A，再把 Link AE 附加到 A；见第三节。当前没有 `GiftBox.AttachEffectsToOwner`、`Host.AttachEffectsToOwner` 或类似的自动给控制器挂 Link 的字段。

### 2.3 多 Link 并存与去重

CommandLink 不实现自己的叠加规则，完全使用 AE 的 `Cumulative`：

```text
Cumulative=No（默认）
  同一 AE 名在 A 上只保留一条 Link
Cumulative=Attacker
  按来源 B 区分：不同 B 的 Link 并存，同一 B 的重复 Link 由 AE 语义处理
Cumulative=Yes
  同源也可叠加，受 MaxStack 限制
Cumulative=House
  按来源 House 区分
```

`GetExecutors` 返回 A 身上全部有效 Link，不按 B 指针二次去重。`Cumulative=Yes` 时同一 B 出现多条 Link，就按多条执行。

```text
没有 Channel / Group / Role / Slot 之类的 A-B 再筛选字段
```

### 2.4 通用 AE 字段

CommandLink 段仍是普通 AE。`Duration`、`InitialDelay`、`Cumulative`、`MaxStack`、`ResetDurationOnReapply`、`Group`、类型过滤、阵营过滤、mark 过滤等通用字段全部按 AE 规则生效；CommandLink 不覆盖 `Cumulative` 或 `Group`。

### 2.5 同步开关

每个 CommandLink AE 可以按命令关闭该 Link 的转发；所有开关默认 Yes，不写等于 Yes。开关只影响对应命令，不改变 Link 有效性、Cumulative、B 能力检查或其他 Link。

```ini
CommandLink.SyncSkill=Yes ; 是否转发 Skill.<Stage>.CommandLink.Skill 指定的技能命令
CommandLink.SyncAttack=Yes ; 是否转发原生 Attack
CommandLink.SyncMove=Yes ; 是否转发原生 Move
CommandLink.SyncAttackMove=Yes ; 是否转发原生 AttackMove
CommandLink.SyncGuard=Yes ; 是否转发原生 Guard
CommandLink.SyncAreaGuard=Yes ; 是否转发原生 AreaGuard
CommandLink.SyncStop=Yes ; 是否转发原生 Stop
CommandLink.SyncScatter=Yes ; 是否转发原生 Scatter
CommandLink.SyncDeploy=Yes ; 是否转发原生 Deploy
```

规则：

```text
No = 该 Link 不转发这一种命令，其他命令照常转发
同一执行者 B 若还有别的 Link，那些 Link 按自己的开关决定
关闭某个命令不等于删除 Link；Link 仍可供其他命令使用
Attack / Move 被原版转成 AttackMove 时使用 SyncAttackMove
Native 命令开关不参与 B 的 IsUsable / Can_Player_* 检查
```

## 三、用 Broadcast 挂载 CommandLink

CommandLink 本身没有“自动挂到 owner”字段。最直接的挂载方式是让**执行者 B** 用 Broadcast 搜索控制器 A：

```text
B 的 Broadcast
-> 搜索 A
-> Broadcast.Types 给搜索到的 A 附加 Link AE
-> Link 的 pSource = B，pObject = A
```

关键点：

```text
Broadcast.Types    = 给搜索到的对象附加 AE
  通常用于 B 侧广播：搜索 A，Link 挂到 A，pSource=B
Broadcast.GetTypes = 给 Broadcast 宿主自己附加 AE，来源是搜索到的对象
  通常用于 A 侧广播：搜索 B，Link 挂到 A 自己，pSource=B
```

两种写法都可以构成 `pObject=A, pSource=B`，取决于 Broadcast 放在哪一端。B 侧广播用 `Broadcast.Types`；A 侧广播用 `Broadcast.GetTypes`。

如果 Broadcast AE 自身的来源不一定是 B，必须设置：

```ini
ReceiverOwn=Yes ; Broadcast 给搜索到的 A 附加 Link 时，把 pSource 强制设为 Broadcast 宿主 B
```

使用 B 的 `AttachEffectTypes` 挂 Broadcast AE 时，通常来源已经是 B；显式写 `ReceiverOwn=Yes` 可以让配置不依赖 Broadcast AE 的来源。

示例：

```ini
[CommandLinkNuke]
CommandLink.Enable=Yes
Duration=-1

[SiloLinkBroadcast]
Duration=-1
ReceiverOwn=Yes
Broadcast.Types=CommandLinkNuke
Broadcast.AffectTypes=GHOST
Broadcast.RangeMin=0
Broadcast.RangeMax=-1
Broadcast.Rate=15
Broadcast.AffectSelf=No
Broadcast.AffectStand=No
```

说明：

```text
Broadcast.AffectTypes=GHOST 选择目标 A 的类型；实际类型名按项目替换
Broadcast.RangeMax=-1 表示全图；0 表示关闭 Broadcast
Broadcast.Types 里的 CommandLinkNuke 会被附加到目标 A 上
Broadcast 的搜索过滤条件决定谁成为 A；这也是 Link 的挂载过滤
```

## 四、Skill 路径

### 4.1 技能标签

写在 A 的 `Skill.Type=Target` 技能段里：

```ini
Skill.Windup.CommandLink.Skill= ; A 的 Windup 阶段开始时，B 要执行的技能段名；空=该阶段不转发
Skill.Channel.CommandLink.Skill= ; A 的 Channel 阶段开始时，B 要执行的技能段名；空=该阶段不转发
Skill.Cast.CommandLink.Skill= ; A 的 Cast 阶段开始时，B 要执行的技能段名；空=该阶段不转发
```

规则：

```text
三段各自读取自己的 CommandLink.Skill，互不覆盖；Skill.Cast.CommandLink.Skill 只是 Cast 段实例
A 的 Skill.Type 仍须为 Target；B 的目标技能必须是 Skill.Type=Target
该键指向的是 B 自己的技能段，不是 A 自己的技能
```

当前不存在以下标签，不要使用：

```text
CommandLink.Channel
Skill.Cast.CommandLink.Channel
Skill.Cast.CommandLink.Command
```

### 4.2 A 的技能可用性

CommandLink 不再给 A 的技能增加自动 Link 前置。A 的可用性完全由普通 Skill 条件（例如 Tech、前置、AE、标记、资源等）决定；没有预设 Link 时也可以施法。

```text
CommandLink 的 Link 只在该阶段开始时检查
没有有效 Link 时该阶段不向 B 转发，A 自己的阶段继续
B 是否存在、Skill.CanCast、READY、费用、冷却、充能、目标合法性由 B 自己的预检和 RequestCast 处理
CommandLinkEffect 不再因 Link 变化通知 Skill UI
```

### 4.3 阶段执行

A 的 `Skill.<Stage>.CommandLink.Skill` 在对应阶段的开始时触发一次：

```text
A 的本次施法目标：TargetKind / Cell / Target
-> 取 A 身上全部有效 CommandLink
-> 逐个检查 B 的目标技能
-> 预检通过后调用 B 的 RequestCast
```

触发位置：

```text
Windup / Channel / Cast 各自在阶段开始时触发自己的 CommandLink.Skill
Windup 时长为 0 时整段跳过，其 CommandLink.Skill 不执行
Channel / Cast 时长为 0 时仍执行阶段开始效果，因此对应 CommandLink.Skill 仍执行
A 的施法仍在两端同步执行
不在阶段结束时再补一次
该 Link 的 CommandLink.SyncSkill=No 时本阶段不向该 B 转发
```

目标传递：

```text
Object 目标：B 的目标技能走 IsValidTarget
Cell 目标：B 的目标技能必须 AllowGround，并走 IsCellAllowed
Self 目标：B 的目标技能必须允许 UseOnSelf
```

B 收到目标后，仍然完整经过自己的 `RequestCast`：

```text
B 的 CanCast
B 的费用、冷却、充能
B 的射程、瞄准和 pending 规则
B 的 Windup / Channel / Cast 阶段
```

不调用 `ForceCast`，不额外发送 `SkillCastEvent::EnqueueBatch`。

### 4.4 B 的目标技能预检

在该 CommandLink 阶段，对每个有效 Link 的执行者 B 逐项检查：

```text
B 存在
B 的目标技能段存在且 Skill.Type=Target
B 的结构化目标技能可执行
B 的 CanCast 通过
B 的目标合法性通过
```

目标合法性按 TargetKind 分支：

```text
TargetKind=Object
  IsCellAllowed
  IsValidTarget

TargetKind=Cell
  目标技能 AllowGround=Yes
  IsCellAllowed

TargetKind=Self
  目标技能 UseOnSelf=Yes
```

预检不通过的 B 静默跳过，不播放 B 的失败反馈。没有可执行 B 时，A 的该阶段仍然完成，只记录 debug 日志。

### 4.5 失败行为与范围

```text
A 的技能目标不符合 A 自己的 Skill.Target.* 过滤时，A 不会开始施法
B 的目标技能不存在、类型错误或预检失败时，跳过该 B
B 在预检通过后仍可能因状态变化在 RequestCast 内失败
A 的 Link 是否有效只看有效 Link 判定，不看 B 的目标技能名单
A 没有有效 Link 时，Skill 本身仍可使用；只是该阶段没有 B 可转发
```

不在本轮实现：

```text
技能 Channel 结束时追加触发
持续引导
引导取消
A 死亡时取消 B
预先锁定 B 的充能
A 通过 Skill 路径发送原版 Attack / Move / Stop
```

## 五、原生命令路径

### 5.1 支持的命令

CommandLink 当前转发以下原生命令：

```text
Attack
Move
AttackMove
Guard
AreaGuard
Deploy
Scatter
Stop
```

这些命令不是 Kratos Skill，不经过 `SkillStatus`，也不使用 `Skill.Cast.CommandLink.*`：

```text
Attack / Move / AttackMove -> Queue_Mission -> MEGAMISSION 事件
Guard / AreaGuard          -> Queue_Mission -> MEGAMISSION 事件
Stop                       -> TechnoClass::ClickedEvent(Idle) -> IDLE 事件
Scatter                    -> TechnoClass::ClickedEvent(Scatter) -> SCATTER 事件
Deploy                     -> TechnoClass::ClickedEvent(Deploy) -> DEPLOY 事件
```

### 5.2 A 的触发条件

```text
A 必须是本地当前玩家拥有的单位
A 身上必须有至少一条有效 CommandLink
A 收到原生 Attack / Move / AttackMove / Guard / AreaGuard / Deploy / Scatter / Stop
```

只有本地当前玩家的输入路径会生成 B 的事件：

```text
AI 控制的 A 不转发
远端玩家的 A 不在本地转发
planning 模式不转发
```

A 自己仍执行原版原生命令；B 收到的是对应的原生命令事件。

### 5.3 事件转发

A 收到的 Attack / Move / AttackMove / Guard / AreaGuard：

```text
Queue_Mission 收到 A 的 mission、target、destination
-> 已经完成 AttackMove 转换的最终 mission
-> 在 Queue_Mission 给 A 入队之前，先给每个有效 B 入队同一 mission / target / destination
```

A 收到的 Stop / Scatter / Deploy：

```text
ClickedEvent(Idle / Scatter / Deploy)
-> 在 A 的对应 ClickedEvent 事件入队之前，先给每个有效 B 调用同一事件
```

B 的事件由原版 EventClass 队列广播；不新增 `SkillCastEvent`、`ForceCast` 或自定义同步事件。

### 5.4 B 的资格检查

| 命令 | B 的必要能力 |
| --- | --- |
| Attack | `Can_Player_Fire` |
| Move | `Can_Player_Move` |
| AttackMove | 必须是 `FootClass`，且 `Can_Player_Move` 或 `Can_Player_Fire` 至少一项 |
| Guard / AreaGuard | `Can_Player_Move` 或 `Can_Player_Fire` 至少一项 |
| Deploy / Scatter | `Can_Player_Move` 或 `Can_Player_Fire` 至少一项 |
| Stop | `Can_Player_Move` 或 `Can_Player_Fire` 至少一项 |

此外每个 B 还必须满足：

```text
B 存在
B 有 Owner
B 没有死亡
B 不在 Limbo
B 处于可活动状态
```

B 是否允许被本机选中由 B 的 `Selectable=` 配置决定。CommandLink 不按当前选中集过滤，也不对多个控制器或同一 B 的事件做特殊去重。

同步开关对应（写在 CommandLink AE，默认都是 Yes）：

```text
Attack      -> CommandLink.SyncAttack
Move        -> CommandLink.SyncMove
AttackMove  -> CommandLink.SyncAttackMove
Guard       -> CommandLink.SyncGuard
AreaGuard   -> CommandLink.SyncAreaGuard
Stop        -> CommandLink.SyncStop
Scatter     -> CommandLink.SyncScatter
Deploy      -> CommandLink.SyncDeploy
Skill 路径  -> CommandLink.SyncSkill
```

### 5.5 队列与同步

```text
B 有几个有效 Link 就按几个 Link 转发；同一 B 是否出现多次由 Cumulative 与挂载配置决定
B 收到转发事件后不会继续转发，只做单跳
原版事件队列容量为 128；转发时为 A 自身事件保留 1 个槽位，队列不足时停止追加 B
转发事件在 A 的自身事件之前入队
```

Kratos 自身技能中靠近目标、攻击和 Stand 中继产生的 `ClickedMission` / `ClickedEvent` 处在原生转发抑制范围内，不会触发 CommandLink 转发。

当前未覆盖：

```text
planning 模式
巡逻等其他未接入口的原生命令
事件同帧执行顺序
B 先执行后目标已经失效的情况
多客户端同步
```

### 5.6 不支持的路径

```text
不把 Attack / Move / Stop 当作 Skill
不为它们提供 Skill.Cast.CommandLink.Command
不使用 Skill.Type=Self 的 CommandLink 分流
不使用 bool 决定是否转发某条原生命令
不由它推导目标技能或 Channel
```

## 六、生命周期、有效性与 UI

```text
Link 跟随 AttachEffectScript 生命周期
A 死亡、A 的 AE 被移除或到期 -> Link 随 A 清理
B 死亡 -> 现有 ObjectUnInit 监听清空 pSource，Link 判定失效，A 的 AE 随后下线
B 暂时进入 Limbo 不会立刻删除 Link；B 的技能执行仍因 Limbo 被拒绝
B 换 House 不会自动删除 Link；技能路径按 B 当前 owner 校验
B 不再能执行当前命令时，技能路径由 CanCast / 目标检查跳过，原生路径由原版能力检查跳过
```

有效 Link 判定：

```text
CommandLinkEffect 处于激活状态
Link 的 Enable=true
宿主的对应对象是 Techno
执行者 B 非空、不等于 A、未死亡
```

存档与读档：

```text
复用 AttachEffectScript 的 AEData、pSource 与 Token 序列化
A 的 AE 子树恢复后，多条 Link 一并恢复
不另建独立关系表
旧原型（曾包含 Channel 字段的版本）的存档结构已缩窄，未做旧存档迁移/兼容验证
```

UI：

```text
CommandLink 不再因激活 / 暂停 / 恢复 / 失效调用 Skill UI
A 的技能可用性由普通 Skill 条件（Tech、前置、AE、标记、资源等）决定
没有有效 Link 时，Skill 仍可能可用；对应阶段的 CommandLink 转发为空
```

## 七、示例

### 7.1 GHOST 引导核弹

```text
A = GHOST，控制器
B = SILO，执行者
```

```ini
[GHOST]
Skills=GhostGuideNuke

[GhostGuideNuke]
Skill.Type=Target
Skill.Target.AllowGround=Yes
Skill.Cast.CommandLink.Skill=SiloLaunchNuke

[SILO]
Skills=SiloLaunchNuke
AttachEffectTypes=SiloLinkBroadcast
; B 不允许被本机选中时写 Selectable=No

[SiloLinkBroadcast]
Duration=-1
ReceiverOwn=Yes
Broadcast.Types=CommandLinkNuke
Broadcast.AffectTypes=GHOST
Broadcast.RangeMin=0
Broadcast.RangeMax=-1
Broadcast.Rate=15
Broadcast.AffectSelf=No
Broadcast.AffectStand=No

[CommandLinkNuke]
CommandLink.Enable=Yes
Cumulative=Attacker
Duration=-1

[SiloLaunchNuke]
Skill.Type=Target
Skill.Target.AllowGround=Yes
; 这里写实际的核弹发射效果
```

执行关系：

```text
SILO 的 Broadcast 搜索 GHOST
-> 给 GHOST 附加 CommandLinkNuke，pSource=SILO
-> GHOST 点击目标
-> GHOST 的 GhostGuideNuke 仍按自身 Skill 条件决定是否可用
-> 对应阶段开始时找到所有有效 Link 的 SILO
-> 对 SILO 的 SiloLaunchNuke 做预检
-> 预检通过后调用 SILO 的 RequestCast
```

说明：

```text
GHOST 的引导阶段配置不限定 Channel / Cast；CommandLink 按 Skill.<Stage> 各自触发
SILO 的发射技能是普通 Skill.Type=Target
SILO 不 READY 时，GHOST 的按钮可能仍然可用；到对应阶段时该 SILO 会被跳过
多个 SILO 同时链接到 GHOST 时，所有有效 SILO 都会收到同一次技能传递
```

### 7.2 angrymob 原生 Attack / Move / Stop

```text
A = NEXUS / 队长，本地玩家控制
B = MEMBER，执行者
```

```ini
[NEXUS]
; A 不需要为原生命令写 Skill
; A 自身仍按原版原生命令行动

[MEMBER]
AttachEffectTypes=MemberLinkBroadcast
Selectable=No

[MemberLinkBroadcast]
Duration=-1
ReceiverOwn=Yes
Broadcast.Types=CommandLinkMob
Broadcast.AffectTypes=NEXUS
Broadcast.RangeMin=0
Broadcast.RangeMax=-1
Broadcast.Rate=15
Broadcast.AffectSelf=No
Broadcast.AffectStand=No

[CommandLinkMob]
CommandLink.Enable=Yes
Cumulative=Attacker
Duration=-1
```

执行关系：

```text
每个 MEMBER 的 Broadcast 搜索 NEXUS
-> 给 NEXUS 附加 CommandLinkMob，pSource=该 MEMBER
-> NEXUS 身上形成多条来自不同 MEMBER 的 Link
-> 玩家直接对 NEXUS 使用 Attack / Move / AttackMove / Stop
-> NEXUS 的有效 Link 执行者收到同一原生命令
```

说明：

```text
不需要 Skill.<Stage>.CommandLink
不需要 Channel
不需要为每个原生命令单独写 bool
B 是否接收由 B 的原生能力检查与配置决定；不按选中集或事件队列额外去重
如果 MEMBER 由 NEXUS 的 GiftBox / Host 创建，可以把 MemberLinkBroadcast 放进 MEMBER 的 AttachEffectTypes 或 GiftBox / Host 的 AttachEffects 列表；由 MEMBER 的 Broadcast 把 CommandLink 挂到 NEXUS，不存在自动的 AttachEffectsToOwner 字段
```

同一个 Link 也会参与技能路径：如果 B 有目标技能，A 的带 `Skill.<Stage>.CommandLink.Skill` 的技能也会把这个 B 当作执行者；没有单独的“技能 Link”或“原生 Link”模式。

## 八、常见错误

```text
错误：写 CommandLink.Channel / Skill.Cast.CommandLink.Channel 来自定义分组
正确：当前已移除；Link 存在就是关系，由 Broadcast / AE 挂载条件决定 A、B 组合

错误：把 Broadcast.Types 和 Broadcast.GetTypes 当成同一种方向
正确：Types 给搜索到的对象附加 AE；GetTypes 给 Broadcast 宿主自己附加 AE，来源是搜索到的对象。B 侧广播用 Types，A 侧广播用 GetTypes

错误：B 的 Broadcast 没写 ReceiverOwn=Yes，并且 Broadcast AE 来源不是 B
正确：写 ReceiverOwn=Yes，确保 Link 的 pSource=B

错误：把 CommandLink 挂在 B 身上并希望 A 控制 B
正确：Link 的 pObject 必须是控制器 A，pSource 必须是执行者 B

错误：省略 CommandLink.Enable=Yes
正确：只有显式 Enable=Yes 才会被识别为 Link

错误：用 Skill.Cast.CommandLink.Command 写 Attack / Move / Stop
正确：原生命令不需要 Skill 标签，走原生命令转发路径

错误：认为 A 的 Guide 技能可用就代表某个 B READY
正确：A 的可用性只由自身 Skill 条件决定；B 的 READY 在该阶段由 B 自己的预检和 RequestCast 校验

错误：以为 Ghost 的 Link 不会收到 Ghost 的原生命令
正确：所有有效 Link 同时供技能路径和原生路径使用；B 是否有能力执行由各路径自己的检查决定
```

## 九、快速索引

| 标签 | 位置 | 默认 | 说明 |
| --- | --- | --- | --- |
| `CommandLink.Enable` | AE 段 | `No` | 唯一 CommandLink 专属标签；只做启用标记，不做 A-B 筛选 |
| `CommandLink.Sync*` | AE 段 | `Yes` | SyncSkill / SyncAttack / SyncMove / SyncAttackMove / SyncGuard / SyncAreaGuard / SyncStop / SyncScatter / SyncDeploy，逐条关闭该 Link 的命令转发 |
| `Skill.<Stage>.CommandLink.Skill` | A 的 `Skill.Type=Target` 技能段 | 空 | 该阶段开始时让该阶段的有效 Link 执行者去执行指定的 Target 技能；Windup / Channel / Cast 各读各的 |

挂载相关（不是 CommandLink 专属标签）：

| 标签 | 位置 | 作用 |
| --- | --- | --- |
| `Broadcast.Types` | B 的 Broadcast AE | 把 Link AE 附加到搜索到的控制器 A |
| `Broadcast.GetTypes` | A 的 Broadcast AE | 把 Link AE 附加到 Broadcast 宿主 A 自己，来源是搜索到的 B |
| `Broadcast.AffectTypes` | B 的 Broadcast AE | 按类型筛选控制器 A |
| `Broadcast.RangeMin` / `Broadcast.RangeMax` | B 的 Broadcast AE | 搜索范围；`RangeMax=-1` 为全图，0 为关闭 |
| `Broadcast.Rate` | B 的 Broadcast AE | 搜索间隔 |
| `Broadcast.AffectSelf` / `Broadcast.AffectStand` | B 的 Broadcast AE | 是否把 B 自己或替身作为搜索目标 |
| `ReceiverOwn=Yes` | B 的 Broadcast AE 或通用 AE 段 | 让 Broadcast 附加 Link 时使用 Broadcast 宿主 B 作为 pSource |

已移除的旧标签：

```text
CommandLink.Channel
Skill.Cast.CommandLink.Channel
Skill.Cast.CommandLink.Command
```

## 十、当前状态与未验证项

已实现：

```text
CommandLink.Enable 启用标记
A 每个 CommandLink 实例的 SyncSkill / SyncAttack / SyncMove / SyncAttackMove / SyncGuard / SyncAreaGuard / SyncStop / SyncScatter / SyncDeploy 开关
A 宿主 / B 来源的方向和自链拒绝
Link 叠加/去重完全由 AE 的 Cumulative 决定
技能路径：A 的 Target 技能 -> B 的 Target 技能
技能阶段 Windup / Channel / Cast 各自读取 CommandLink.Skill
原生命令 Attack / Move / AttackMove / Stop 转发
原生命令 Guard / AreaGuard / Deploy / Scatter 转发
B 的原生能力检查
Kratos 自身原生指令的抑制保护
```

尚未实机验证：

```text
多客户端同步
OutList 队列满载和保留槽
planning 模式
转发事件在 A 之前入队的同帧执行顺序
B 先执行后目标已经失效
与现有 Kratos / Ares / Phobos hook 的运行时共存
新格式存读档
旧原型存档兼容
```

当前未支持：

```text
持续引导、Channel 结束触发、取消、A 死亡取消 B、预留 B 充能
AI 或远端控制器触发的原生命令转发
巡逻及上述清单之外的原生命令
planning 模式
GiftBox / Host 的自动给 owner 挂 Link 字段
```
