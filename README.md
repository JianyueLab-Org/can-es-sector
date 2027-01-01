# CAN-sector

[CeruleanAvi](https://ceruleanavi.net/) 的 EuroScope 扇区包，AIRAC 2612。九个情报区各一个目录，都放在 `PRC` 文件夹里：`PRC\ZBPE` `PRC\ZGZU` `PRC\ZHWH` `PRC\ZJSA` `PRC\ZLHW` `PRC\ZPKM` `PRC\ZSHA` `PRC\ZWUQ` `PRC\ZYSH`。

## 使用

1. 把整个目录放到路径里没有中文的位置，先关掉 EuroScope，双击一次根目录的 `reset.bat`。EuroScope 每次启动都会把 `ipaddr.txt` 改写成 VATSIM 的服务器列表（只剩 AUTOMATIC、SweatBox），`reset.bat` 会写回 CAN 的服务器，并把这个文件设成只读，ES 就改不了了。下载或 git 拉取都不会保留只读属性，所以重新下载后要再运行一次。
2. 双击 `PRC\<FIR>\<FIR>.prf`（每个情报区只有这一个），插件会自动加载。
3. 屏幕只有两种：雷达（`ACC`、`APP` 文件夹，每个席位一个同名 ASR，如 `APP\ZBAA_APP.asr`）和 GR（Ground Radar display，`GR` 文件夹）。塔台席位是 GR 扇区，文件名不带席位类型（`GR\ZBAA_GR.asr`、`GR\ZBAA_E_GR.asr`），没有单独的地面窗。GR 扇区地面标牌由 Ground Radar 插件画，显示机场 10 NM 内的航空器；右下角是五边视图：该机场在跑道对话框里勾选的进场跑道放在右边，左边是 15 NM 五边和每海里刻度，五边上的航空器标呼号、高度（十米）和地速（km/h），落本场的亮、其他的暗。地面上的航空器只在 GR 扇区显示，区调、进近雷达屏幕上不显示（EuroScope 把地面慢速航空器当作应答机待机，雷达屏幕不显示待机目标）。`F1` + 数字是 9 个快捷键：主区调、主机场的 APP / 塔台 GR，然后是其他主扇区（只有 `<ICAO>_CTR`）和机场 APP（主机场取席位最多的，如 ZBAA、ZGGG、ZSSS）；顶栏的扇区选择（最近打开的 ASR）只放主扇区和 GR 扇区：先是本区的区域主扇（只有 `<ICAO>_CTR`，如 ZBAA_CTR、ZBHH_CTR，不含 ZBAA_W_CTR 这类分扇，最多 4 个），再是席位最多的机场的塔台 GR，一共最多 9 个；其余用 F1 快捷键或 File → Open 打开。
4. 连线：Connect，服务器下拉里只有 CAN 的四个 FSD 服务器（`ipaddr.txt`：CAN-Tokyo、CAN-Hangzhou、CAN-Beijing、CAN-HongKong，端口 6809，默认 CAN-Tokyo），不连 VATSIM。呼号下拉里是全部席位（`Data\Settings\Profile.txt`），选中后 INFO 行自动填好席位名称。

## 分扇管制

按频率认人、按接管顺序合扇：

- **扇区归属**（ESE `[AIRSPACE]`）：每个空域块一个 `SECTOR`，`OWNER` 依次是本扇区、接管它的上级扇区，一直往上。没人开的分扇自动归上级。EuroScope 的移交对象、下一席位、本席空域都按这个算。vatSys 的接管链到进近为止，不会把进近、塔台交给上面的区调；`tools/apply_ese.py` 按扇区范围找出每个进近扇区所在的区调扇区、每个塔台所在的进近扇区，把它们的链接在后面。这样进近、塔台不在线时，区调还管着这块空域，落地的航空器留在区调的 inbound / 本席列表里，不会掉进 exit list。
- **实时扇区显示**（JurinasSector 插件）：按每个在线管制员的主频认他坐哪个扇区（同频多扇区时先看呼号、再看机场前缀），没人坐的扇区归接管它的上级。和 vatSys 一样，只把自己的空域整块提亮：在背景上盖一层中性的浅灰，不画框，不写呼号和频率，其他管制员的空域也不上色。别人拿走的部分不亮，包括本来归我、被别人开走的分扇（任何高度层），以及我区调空域里别人开的进近和塔台扇区。区调扇区不会挖掉下面的进近。视野小于 8 NM 时不画。
- **静态扇区线**（只有线，不带扇区名和频率文字）：`SECTORS high`（区调高空扇区线）放在所有雷达屏幕上，一直显示；`SECTORS low`、`SECTORS APP`、`SECTORS TWR`、各席 `<呼号> boundary` 按各席的默认图层打开。
- **激活后显示**（JurinasSector 插件）：在 EuroScope 跑道对话框（Active airport/runway）里勾选机场（进场或离场任一栏）后：
  - 该机场的 RNAV 进场程序，带航路点名（不写程序名），航路点名下面标出程序的限制高度（米，按航图写法：数字下面一横为不低于，上面一横为不高于，上下都有为保持；一个点有几个限制时上下叠放，高的在上。取自同一周期 NavData 的 STAR 和进近数据（英尺换回米：落在米制高度层上的按高度层表，如 13800 ft → 4200；其余用该机场航图上印的米 / 英尺对照，优先取印有这个点名、这条跑道的那张图，例如 3380 ft → 航图 1028/3370' → 1028；航图上找不到的，整百英尺取到 50 米，更细的取到 10 米），按画出来的那条 STAR 取，只算勾选的进场跑道；只在程序规定了限制的点上写，和前一个点相同的不重复写），右上角 MAPS 左边的 ALT 按钮或 `.jalt` 开关。视野宽于 600 NM 不画进场，宽于 450 NM 不写点名和高度。如果同时勾了具体的进场跑道，只显示这些跑道的进场。ZSPD SASAN1 这类数字结尾的 RNAV 程序也算 RNAV；带 DME 定位点（如 D202X）的传统进场不自动显示，可在 Display Settings 里手动打开。勾了进场跑道后，每条 STAR 从它的终点（通常是 IAF）接着画出这条跑道的进近，一直画到复飞点，不画复飞段。同一个点能接上几种进近时，按 ILS、LOC、RNP、VOR、NDB 的顺序选一种。进近数据来自 NavData 的 `apps.txt`，构建时导出到 `Data\Plugins\JurinasSectorpps.txt`。STAR 如果结束在雷达引导点上，那里没有进近可接，就只画到 STAR 终点。

插件命令（每个雷达屏幕单独开关，存进 ASR）：`.jsec` 开关实时扇区，`.jgnd` 开关地面图，`.jstar` 开关进场程序，`.jalt` 开关进场限制高度，`.jmap`（或右上角 MAPS）打开 Display Settings 窗口：顶上是筛选框（输入 `ZSSS`、`STAR`、`跑道` 之类，英文路径和 vatSys 中文名都能搜），下面是带勾选框的树，第一组是插件开关（实时扇区、地面图、进场程序、限制高度），后面按 ACC / TMA / ENR / AD / Airports 分组列出本情报区所有图层，勾一个组就打开组里全部图层，改了马上生效。

## 图层

所有地图（管制区外廓、扇区线、航路、航路点、导航台、机场、跑道编号、程序、MVA、自由文本）都由 JurinasSector 插件绘制，不交给 EuroScope：GDI+ 抗锯齿、同一套字体，画在 ES 缓存的背景位图上，只有缩放、平移或开关图层时才重画。地面图按屏幕切成 256 像素的块缓存，平移时只画新露出的块，内存随屏幕大小走（1080p、4K 都一样）；拖动时 ES 只挪旧背景、松手才重画，插件在拖动的每一帧补画新露出的边条。

- 图层数据在 `Data\Plugins\JurinasSector\maps\<FIR>.txt`。
- 各席默认打开的图层写在 ASR 的插件数据里（`JurinasFir`、`JurinasLayers`，图层用 8 位 ID 表示）。ES 的 Display settings 里不列出这些图层。
- 雷达屏幕右上角的 **MAPS** 按钮（或 `.jmap`）打开插件的 Display Settings 窗口，和 EuroScope 自己的显示设置对话框一样用：筛选框 + 勾选树（ACC / TMA / ENR / AD / Airports → ICAO → 程序类别 → 图层），图层同时写英文名和 vatSys 中文名，勾一个组就开关组里全部图层，空格或双击图层名也能开关，Esc 关闭。保存 ASR 后记住。
- 区调（CTR）席位默认还打开各机场的跑道道面。所有席位的 ASR 都打开地面图（视野小于 80 NM 时显示）。
- 默认图层（`tools/apply_defaults.py`）：所有雷达席位（区调、进近、塔台）都打开 VOR 和 VOR 识别码、机场符号、主要机场代码，以及区域扇区线（高空）和全部进近扇区边界；NDB 放在 Display Settings 的 `ENR/NDB`、`ENR/NDB IDs`，需要时自己打开。
- 五边延长线不再是默认图层：在 EuroScope 跑道对话框里勾选跑道（进场或离场都算）后，插件才给这条跑道画延长线，从跑道入口向外 10 NM，两侧对称刻度，每 1 NM 一个短刻度、每 5 NM 一个长刻度；取消勾选就消失。原来的 `APP centrelines` 图层还留在 Display Settings 里，需要时可手动打开。
- 线型按 EuroScope 的习惯（`tools/apply_linestyle.py`）：除管制区外廓（2 px）和区调席位边界（1.5 px）外一律 1 px 细线，主次靠亮度区分；边界全是实线，只有低空扇区分界用虚线；程序（SID / STAR / IAP）和 MVA 略透明，压在航迹下面；五边延长线从跑道入口画 10 NM，两侧对称刻度，每 1 NM 短刻度、每 5 NM 长刻度。
- 实时扇区和进场程序也画在背景位图里；插件每秒检查一次在线管制员和激活机场/跑道，变了才重画。文字每种只渲染一次，之后直接贴图。

## 默认窗口

SIL、SEL、DEP、ARR 列表默认打开，FP、CONFLICT 等关闭。SIL、SEL、DEP 从顶部往下首尾相接（General 设置里的 Connect SIL to top / SEL to SIL / DEP to SEL），每个列表按内容自动伸缩，上面的变长下面的跟着往下移，不会互相挡住；EuroScope 不能把 ARR 接进这一串，所以 ARR 放在顶部右边单独一列（`m_X:930`），同样按内容伸缩。列表背景透明，表头白色。列表和管制员列表、METAR 列表的位置写在 `Data\Settings\Lists.txt`、`Layout.txt`。

sct 里只留 ES 工作要用的内容（航路点、导航台、机场、跑道、航路、管制区外廓），程序图、GEO、REGIONS 和自由文本都不写进 sct/ese。

## 地面图

由 JurinasSector 插件绘制（GDI+ 抗锯齿，支持半透明），不写进 sct，所以 EuroScope 的图层列表里也没有几百个地面图层。

- 88 个机场。ZBAA ZBAD ZBHH ZBSJ ZBTJ ZBYN 用 `ground.json` 的详细地面图。
- 配色完全按 `style.json`。唯一例外：`style.json` 的跑道端标牌（`border_runway`）是白底白字，字改用 `style.json` 的 `black`。
- 每个图层按视野宽度显示：滑行道线在视野 30 NM 以内就显示，机位和引导线 8–12 NM 以内，机位号 6 NM 以内，看整个机场时滑行道和机位都在。文字用 Segoe UI Variable Text Semibold（Win11 自带，旧系统退到 Segoe UI Semibold），按字形轮廓绘制：滑行道名、跑道号等标牌是圆角底板加一圈细边，机位号这类无底板的文字带一圈柔和的暗色描边。

## ATIS

`ATIS\` 下是各情报区的 vATIS 配置（每个情报区一份）。用法：vATIS → Profiles → Import，选对应情报区的 json。vATIS 独立连线，和 EuroScope 无关。

## 插件

全部放在 `Data\Plugins`，九个区共用一份：

| 插件 | 加载于 | 作用 |
|---|---|---|
| JurinasSector | 全部 | 自写：地图、地面图、实时扇区。源码 `tools/plugin` |
| TopSky | 全部 | 标牌、米制高度层、告警、进近线等 |
| Ground Radar plugin | 全部 | 地面标牌、停机位（`GRpluginStands.txt`）；朝向线；点标牌呼号 → 地面状态菜单设 STUP / PUSH / TAXI / LUAW / DEPA / DICE / ONB；应答机和分配的不一致时第一行显示分配的编码（告警色，`ASSR_E`）；第三行是暂存栏（`RMK`），点它输入，输入 STUP / PUSH / TAXI 等就设成地面状态，其他文字留在标牌上；GR 扇区按最长跑道转成横向铺满屏幕 |
| RDF | 全部 | 频率上有人通话时画方位线 |
| VCH（Jan Fries，GPL v3） | 全部 | 机组的放行 / 开车 / 推出 / 滑行 / 起飞请求：DEP 列表的 REQ（请求和排队号，点开请求菜单）、RQT（请求时间），列表按 RQT 排序 |
| CAN Discord | 编译后加入 | 自写：Discord 状态。源码 `tools/discord` |

**CAN Discord**：在 Discord 个人状态里显示 “Controlling with CAN”（观察员显示 “Observing on CAN”），第二行是呼号 · 主频 · 正在管制的航空器数，大图是 CAN 图标，鼠标移上去显示平台和呼号，下面两个按钮：CAN 和 Join us，都打开 https://ceruleanavi.net/，并显示上线时长。只在连上服务器时显示，下线、Sweatbox、回放时清掉。设置在 `Data\Plugins\CANDiscord\CANDiscord.txt`，必须填 `client_id`：在 https://discord.com/developers/applications 新建一个应用，把 Application ID 填进去，应用名就是 Discord 上显示的标题。命令 `.discord` 本次开关。用 `tools\discord\build.bat` 编译出 `Data\Plugins\CANDiscord\CANDiscord.dll` 后，在 EuroScope 的 OTHER SET → Plug-ins 里加载。

## 标牌和配色

标牌族名 `CAN-sector`，以 TopSky 开发者模板（Setup A）为底，保留它的告警和系统项：

- 未挂标牌：呼号；高度 地速
- 挂标牌：呼号 尾流；高度 升降趋势 CFL 飞行规则 地速；RFL 指定航向 速度 升降率 自由文本 备注
- 详细：呼号 尾流；高度 升降趋势 CFL 飞行规则 地速；目的地 机型；航路点 航向 速度 升降率；RFL 自由文本 备注

详细标牌上左键点航路点打开直飞菜单，点航向、速度、升降率打开各自的菜单。没有指定时显示占位文字，同样可以点。

航向拉线（TopSky 的 AHDG vector）：左键点航空器的位置符号开始拉线，再点一次设定航向；点在航路点或导航台上设为直飞。右键取消，按住 ALT 时不吸附航路点。

许可进近后 CFL 显示 `ILS`，许可目视进近显示 `VA`。应答机和分配的不一致时，呼号后面显示分配的编码。已设落地跑道时，挂标牌和详细标牌的告警行显示跑道。移交后最后一行显示对方频率，点一下清掉。

配色统一按 `style.json` 的灰色系（`tools/apply_theme.py`）。雷达、地面背景统一用 style.json 里机场区域的中灰 `737373`，和 VATPRC vatSys 的中灰底一个思路：管制区外廓是柔和的浅灰 `A3A3A3`、2 px，插件最后画它，不会被同一条边上的扇区线盖住；航路是半透明的深灰细线；航路点、导航台和次要文字比背景暗；VOR / NDB 三字码用背景色，平时看不见，开扇后在自己提亮的空域里显出来，扇区边界和参考的 vatSys 画面一样用白色和浅灰（区调席位、进近、塔台边界白，区域扇区线浅灰），自己的空域只比背景亮一点，重点内容比背景亮，包括进场 / STAR 浅绿 `A6EBC4`、进近 / 待接收浅蓝 `BFE3FF`、离场 / SID / 协调浅橙。塔台跑道道面用 style.json 的跑道色 `313131`。拖动地图时 ES 先用黑色填新露出的边条，插件会先铺背景色再补画。TopSky 的 100 多个颜色（窗口、菜单、地图、跑道、冲突和间隔工具、CPDLC）、EuroScope 的协调、冲突、航路检查等条目、Ground Radar 的选中框，也都换成了这套配色；`TopSkySettings.txt` 里原来没有的颜色由 `apply_theme.py` 补在文件末尾。EuroScope 自己的顶栏和列表标题栏是写死在 EuroScope.exe 里的墨绿色（`RGB(11,65,54)`），配置文件改不了。插件自己的颜色（实时扇区、标签、MAPS / ALT 按钮、进场程序、限制高度、背景）写在 `Data\Plugins\JurinasSector\colours.txt`。标牌按 vatSys（VATPRC）的习惯：本席管辖浅绿 `C8FFC8`、待接收深蓝 `0000BC`、移交中浅橙 `FFCD69`；非本席深灰、已移交和未知更浅的深灰；告警黄、紧急深红。地面标牌离场橙、进场蓝，未知用浅灰，因为机坪是深色的。高度和 CFL 用米制四位数（十米为单位），地速 km/h。雷达标牌第一行末尾在应答机和分配的不一致时用黄色显示分配的编码（一致就不显示）；完整 / 详细标牌最后一行末尾是备注（暂存栏），没有备注时显示 `+`，点它弹出输入框：输入 STUP、PUSH、TAXI、LUAW、DEPA、DICE、ONB、STBY（大小写都行）就设成对应的地面状态，其他文字作为备注留在标牌上，清空就删掉备注。

`TopSkyAirspace.txt` 是中国米制 RVSM 高度层表加 88 个机场的过渡高度层，没有数据的机场按 11800 ft（3600 m）。

## 重新生成

需要 Python 3.10+，无第三方依赖，以及 `tools/build_es.py` 文件头列出的原始数据。

```powershell
python -X utf8 tools/build_es.py            # 九个区全部
python -X utf8 tools/build_es.py --charts <航图目录>  # 限制高度按航图上的米数（目录里按 <ICAO>\*.pdf 放各机场航图，需要 PyMuPDF）
python -X utf8 tools/build_es.py --fir ZBPE # 只生成一个区（共用文件也会重写）
python -X utf8 tools/apply_theme.py         # 生成后再跑一次：套用灰色配色
python -X utf8 tools/apply_linestyle.py     # 再跑一次：地图线型改成 ES 习惯
python -X utf8 tools/apply_defaults.py      # 再跑一次：各席默认图层（VOR、机场），延长线改为按激活跑道显示
python -X utf8 tools/apply_ese.py           # 再跑一次：每条跑道加 RV（雷引）SID/STAR；进近、塔台扇区补上上级区调的 OWNER
tools\plugin\build.bat                      # 重编 JurinasSector.dll（需要 VS 2022 C++ 工具，先关 EuroScope）
tools\discord\build.bat                     # 编译 CANDiscord.dll（同上）
```

`tools/plugin/selftest.cpp` 检查插件的数据读取和接管规则（编译命令写在文件头）。

## 用 X-Plane 导航数据更新

`tools/NavUpdate`（C#，需要 .NET 10 SDK）从 X-Plane 12 的导航数据更新 sct / ese：

```powershell
dotnet run --project tools/NavUpdate -c Release -- --out D:
avtest   # 先输出到别处对比
dotnet run --project tools/NavUpdate -c Release --                   # 覆盖本包九个区（自动找 PRC 文件夹）
dotnet run --project tools/NavUpdate -c Release -- --sector "I:\VS Code Project\my-es-sector" --fir ZBPE
```

- 数据目录默认 `K:\SteamLibrary\steamapps\common\X-Plane 12\Custom Data`（Navigraph 更新后的数据），`--xp` 可改成别的目录，例如 `X-Plane 12\Resources\default data`。
- 更新：`[VOR]` `[NDB]` `[FIXES]`（管制区外廓外扩 1° 内的航路点和导航台，加本区机场的终端区定位点）、`[HIGH AIRWAY]` `[LOW AIRWAY]`、`[AIRPORT]` 位置、`[RUNWAY]` 入口坐标、`[INFO]` 的 AIRAC，以及 ese 的 `[SIDSSTARS]`（来自 CIFP，进场是公共段 + 跑道过渡，离场是跑道过渡 + 公共段）。
- 不动：边界、席位、空域、插件地图。原来列出、但 X-Plane 数据里没有的点（如旧程序的 DME 弧定位点）保留原行；已有跑道沿用原来的磁航向；没有 CIFP 的机场保留原来的程序行。
- X-Plane 数据的周期比扇区里写的旧时不写入（例如 2611 不会覆盖 2612），确认要写加 `--force`。
