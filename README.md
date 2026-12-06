# jurinas-sector

Jurina 自用的 EuroScope 扇区，上 VATSIM 用，AIRAC 2612。数据和 Jurina 自己的 vatSys 扇区（`G:\vatSys\my-sector`）同源，之后在图形上做的改动也移植了进来。九个情报区各一个目录：ZBPE ZGZU ZHWH ZJSA ZLHW ZPKM ZSHA ZWUQ ZYSH。

## 使用

1. 把整个目录放到路径里没有中文的位置。
2. 双击情报区目录里的 `<FIR>.prf`（每个情报区只有这一个），插件会自动加载。
3. ASR 按席位类型放在 `ACC`、`APP`、`TWR` 三个文件夹里，每个 vatSys 席位一个同名 ASR（`APP\ZBAA_APP.asr` 等），地面窗是 `TWR\<ICAO>_GND.asr`。`F1` + 数字是 9 个快捷键：主区调、主机场的 APP / TWR / 地面窗，然后是其他主扇区和机场 APP（主机场取席位最多的，如 ZBAA、ZGGG、ZSSS）；其余用 File → Open 打开。
4. 连线：Connect，服务器用 EuroScope 默认的 VATSIM 服务器。呼号下拉里是全部席位（`Data\Settings\Profile.txt`），选中后 INFO 行自动填好 vatSys 的 ControllerInfo。

## 分扇管制

和 vatSys 一样按频率认人、按接管顺序合扇：

- **扇区归属**（ESE `[AIRSPACE]`）：每个 vatSys 空域块一个 `SECTOR`，`OWNER` 依次是本扇区、列出它的上级扇区（vatSys `ResponsibleSectors`），一直往上。没人开的分扇自动归上级。EuroScope 的移交对象、下一席位、本席空域都按这个算。
- **实时扇区显示**（JurinasSector 插件）：与 vatSys OnlineSectors 规则相同。按每个在线管制员的主频认他坐哪个扇区（同频多扇区时先看呼号、再看机场前缀），没人坐的扇区归接管它的上级。按持有人上色，自己的空域用青绿色加粗；每人在自己最大的那块空域上标出呼号和频率。视野小于 8 NM 时不画。
- **静态扇区线**（GEO + 自由文本，取 vatSys `ACC 区域` / `TMA 终端` 的 `Boundaries.xml`）：`SECTORS high`（区调高空扇区线和邻区扇区名、频率）放在所有雷达屏幕上，一直显示；`SECTORS low`、`SECTORS APP`、`SECTORS TWR`、各席 `<呼号> boundary`、`SECTORS freq` 按 vatSys 各席的图层设置打开。
- **激活后显示**（JurinasSector 插件）：在 EuroScope 跑道对话框（Active airport/runway）里勾选机场（进场或离场任一栏）后：
  - 该机场各交接点的进场交接高度（vatSys `交接高度 · <ICAO>`），例如 `AVBOX ARR BJE>BJA 5100/5400M`；
  - 该机场的 RNAV 进场程序，带航路点名，入口点下标出程序名。如果同时勾了具体的进场跑道，只显示这些跑道的进场（按图名里的跑道筛选）。vatSys 按程序名格式区分 RNAV/传统，会把 ZSPD SASAN1 这类数字结尾的 RNAV 程序归成 `STAR CONV`；这里 `STAR CONV` 里不含 DME 定位点（如 D202X）的也算 RNAV。带 DME 点的传统进场不自动显示，可在图层菜单里手动打开。

插件命令（每个雷达屏幕单独开关，存进 ASR）：`.jsec` 开关实时扇区，`.jgnd` 开关地面图，`.jhdo` 开关进场交接高度，`.jstar` 开关进场程序，`.jmap` 打开图层菜单。

## 图层

所有地图（管制区外廓、扇区线、航路、航路点、导航台、机场、跑道编号、程序、MVA、自由文本）都由 JurinasSector 插件绘制，不再交给 EuroScope：GDI+ 抗锯齿、同一套字体，画在 ES 缓存的背景位图上，只有缩放、平移或开关图层时才重画。地面图按屏幕切成 256 像素的块缓存，平移时只画新露出的块，内存随屏幕大小走（1080p、4K 都一样）；拖动时 ES 只挪旧背景、松手才重画，插件在拖动的每一帧补画新露出的边条，所以不会出现黑框。

- 每个 vatSys 图层对应插件的一个图层，数据在 `Data\Plugins\JurinasSector\maps\<FIR>.txt`。
- 各席默认打开的图层按 vatSys `Positions.xml` 的 Maps，写在 ASR 的插件数据里（`JurinasFir`、`JurinasLayers`，图层用 8 位 ID 表示）。ES 的 Display settings 里不再列出这些图层。
- 雷达屏幕右上角的 **MAPS** 按钮（或 `.jmap`）打开图层菜单：ACC / TMA / ENR / AD / Airports → ICAO → 程序类别 → 图层，点一下开关，保存 ASR 后记住。ES 菜单显示不了中文，所以菜单里用英文名（`menu_path`，例如 `ENR/Waypoints`、`Airports/ZBAA/TWR runway`）。
- 区调（CTR）席位默认还打开各机场的跑道道面，并关掉地面图（不显示滑行道）；其他席位的 ASR 都写明打开地面图。
- 边界线按 vatSys 的线宽和线型：区调边界、管制区外廓、高空扇区实线，进近 / 塔台边界和低空扇区虚线。
- 实时扇区、进场程序和交接高度也画在背景位图里；插件每秒检查一次在线管制员和激活机场/跑道，变了才重画。文字每种只渲染一次，之后直接贴图。

## 默认窗口

列表（SIL、SEL、DEP 默认打开，ARR、FP、CONFLICT 等关闭）和管制员列表、METAR 列表的位置取自参考包（`--plugins-from` 的 `data\Settings\Lists.txt`、`Layout.txt`），写到 `Data\Settings`。参考包里用到 MTEPlugin、VCH、RouteCheck 的列去掉，它们的点击功能清空；放行列表另加 MTEP by Jurina 的 RT、CHK 两列。
- sct 里只留 ES 工作要用的内容（航路点、导航台、机场、跑道、航路、管制区外廓），程序图、GEO、REGIONS 和自由文本都不再写进 sct/ese。

## 地面图

由 JurinasSector 插件绘制（GDI+ 抗锯齿，支持半透明），不再写进 sct，所以 EuroScope 的图层列表里也没有几百个地面图层了。

- 来源：优先 `ground.json` + `style.json`（ZBAA ZBAD ZBHH ZBSJ ZBTJ ZBYN），其他 82 个机场用 vatSys `Ground.xml`。
- 配色在 `tools/build_es.py` 的 `PALETTE`：草地绿、黄色滑行线、蓝色航站楼、红色热点和关闭区、橙红等待点，滑行道名做成黑底黄字的标牌样式，机位号浅青色。
- 每个图层按视野宽度显示（`ground.json` 的 lod），机位号、引导线放大后才出现。文字用 Segoe UI Variable Text Semibold（Win11 自带，旧系统退到 Segoe UI Semibold），按字形轮廓绘制：滑行道名、跑道号等标牌是圆角底板加一圈细边，机位号这类无底板的文字带一圈柔和的暗色描边。

## vATIS

`vATIS\` 下是 vatSys 扇区的 vATIS 配置（每个情报区一份，ATIS 格式和预设和 vatSys 那边一样），生成时从 `G:atSys\my-sectoratis` 原样复制。用法：vATIS → Profiles → Import，选对应情报区的 json。vATIS 独立连线，和用 EuroScope 还是 vatSys 无关。

## MTEP by Jurina（航路检查）

自写插件（`tools/mtep`，`Data/Plugins/MTEP/MTEP.dll`），数据来自 VATPRC 的公开接口 `https://uniapi.vatprc.net/api/flights/by-callsign/<呼号>/validation`（不用登录）。列表里出现的航班在后台查询，2 分钟刷新一次，计划改动后 20 秒再查（接口读的是 VATSIM 数据流，比改计划慢一点）。

放行（DEP）列表多两列：

- **RT**（呼号后面），规则同 MTEP：`Y` 航路是批复航路、高度对；`S` 没有批复航路数据、航路结构正确、高度对；`P` 部分航路错误、高度对；黄色 `Y`/`S`/`P` 是航路同上但巡航高度错；`X` 航路和高度都错；`?` 无数据（不在 VATPRC 数据流里或接口连不上）。
- **CHK**（RFL 后面），有问题时用黄字写出是什么问题：`RTE` 不是批复航路、`AWY` 航路结构（直飞段、未知航路点、逆向、需批准的航路）、`RFL` 巡航高度、`RVSM` `RNAV1` `RNPAR` 设备、`TYPE` 机型、`WTC` 尾流、`APT` 机场、`WX` 飞行规则。

两列的点击一样：

- **左键**：检查详情私信发给自己（聊天栏 `MTEP`）：起降机场、机型、申报高度、申报航路、每一条问题、推荐（批复）航路及其高度要求；第一条推荐航路同时复制到剪贴板。也可以输入 `.mtep <呼号>`。
- **右键**：直接放行（设放行标志）。起飞机场开了多条离场跑道时，先弹出跑道菜单，选了跑道后自动放行；如果选的还是原来的跑道，一分钟内再右键一次即可放行。

高度显示为 `S0980 (FL321)`，S 后面是十米为单位的米制高度。`.MTEP RC <起飞> <落地>` 这类按城市对查航路的功能没有做：对应接口 `/api/navdata/preferred-routes` 需要登录 VATPRC 账号。

## 插件

全部放在 `Data\Plugins`，九个区共用一份：

| 插件 | 加载于 | 作用 |
|---|---|---|
| JurinasSector | 全部 | 自写：地面图、实时扇区。源码 `tools/plugin` |
| TopSky | 全部 | 标牌、米制高度层、告警、进近线等 |
| Ground Radar plugin | 全部 | 地面标牌、停机位（`GRpluginStands.txt`） |
| RDF | 塔台 / 地面 | 频率上有人通话时画方位线 |
| MTEP by Jurina | 全部 | 自写：放行列表的航路检查（VATPRC API）。源码 `tools/mtep` |

TopSky、Ground Radar、RDF 的 DLL 和数据文件、ICAO 表、机型性能表在生成时从 `--plugins-from`（默认 `J:\EuroScope\Sector-main`）复制。配置文件由本项目生成。

## 标牌和配色

标牌族名 `jurinas-sector`，以 TopSky 开发者模板（Setup A）为底，保留它的告警和系统项，显示行换成 vatSys 的布局：

- 未挂标牌（vatSys Limited）：呼号；高度
- 挂标牌（Normal）：呼号 尾流；高度 升降趋势 CFL 地速；第一行另加落地跑道
- 详细（Extended）：呼号 尾流；高度 升降趋势 CFL 地速；目的地 机型；下一航路点

颜色取 vatSys `Colours.xml`。雷达、地面背景统一纯黑（拖动时 ES 先用黑色填新露出的区域，这样不会出现色块）；插件自己的颜色（实时扇区、标签、MAPS 按钮、进场程序、交接高度）是插件里的固定配色。标牌：本席管辖白、待接收青、移交中琥珀、已移交灰、非本席灰、紧急红，地面标牌离场绿、进场蓝。高度和 CFL 按 vatSys LevelTools 用米制四位数，地速 km/h。

`TopSkyAirspace.txt` 是中国米制 RVSM 高度层表加 88 个机场的过渡高度层。参考包里没有的按 11800 ft（3600 m）。

## 迁移了什么

| 内容 | 来源 | ES 里的位置 |
|---|---|---|
| 管制区外廓 | `ACC 区域/管制区外廓` | `[ARTCC]` `<FIR> FIR` |
| 扇区空域和接管顺序 | `Volumes.xml`、`Sectors.xml` | ESE `[AIRSPACE]`、插件 `sectors.txt` |
| 扇区线和扇区频率 | `ACC 区域`、`TMA 终端` 的 `Boundaries.xml` | 插件图层 |
| 进场交接高度 | `Boundaries.xml` 的 `交接高度 · <ICAO>` | 插件 `handover.txt` |
| 激活跑道的进场程序 | `<ICAO> PROC` 的 STAR 图 | 插件 `procs.txt` |
| 航路（ABGR、RNAV → High，其他 → Low） | `ENR 航路`，按名称从 NavData 解析 | `[HIGH AIRWAY]` / `[LOW AIRWAY]` |
| 航路点、导航台 | 同上 | `[FIXES]` `[VOR]` `[NDB]` |
| 机场、跑道 | vatSys 机场表；跑道入口取 NavData | `[AIRPORT]` `[RUNWAY]` |
| 离场、进场、进近图 | `<ICAO> PROC` | 插件图层（`maps\<FIR>.txt`） |
| 离场 / 进场分配 | `Airspace.xml` + NavData 航段 | ESE `[SIDSSTARS]` |
| 跑道延长线、MVA、塔台跑道道面和编号 | `Tower.xml`、`MVA.xml` | 插件图层 |
| 地面图 | `ground.json` / `Ground.xml` | 插件 `ground.txt` |
| 停机位 | 机位号 | `GRpluginStands.txt` |
| 席位和 ATIS | `Sectors.xml`、`Positions.xml`、`ATIS.xml`；地面、放行、机坪等没有扇区的呼号，频率和英文名取 `sources/vatprc-public-positions-*.json` | ESE `[POSITIONS]` |
| 呼号列表和 INFO 行 | `Positions.xml` 的每段 ControllerInfo（按 `Callsign` 分呼号） | `Profile.txt` |
| 各席默认图层 | `Positions.xml` 的 Maps | 每席一个 ASR（插件数据 `JurinasLayers`） |
| 标牌 | `Labels.xml` | `Tag.txt` |

没有迁移：vatSys 插件本身（OnlineSectors 的功能由 JurinasSector 重写）。ControllerInfo 里的 “Automatic Activation DO NOT TOUCH” 行：区调席位换成和 vatSys 一样格式的 `Covering [BJ 128.300, BJE 120.350, ...]`，列出本席扇区和它下面的全部区调分扇（本席在前，其余按名称排序）；其他席位去掉这一行。

## 已知限制

- ESE 席位的应答机范围统一写 `0101-6777`。
- EuroScope 只有三行 INFO（ATIS2–4），vatSys ControllerInfo 的第三行起合成一行，用 ` | ` 隔开。
- ZGNN_DEL 在公开席位表里没有频率，只进了呼号列表，没进 ESE。
- Profile 的可见范围按席位类型给默认值（区调 600、进近 150、塔台 50、地面 20 NM）。
- 重新生成时，prf 里 EuroScope 自己保存的内容（`LastSession`、ATIS、最近文件等）会保留。想全部清掉、回到生成时的样子，关掉 EuroScope 后双击根目录的 `reset.bat`（等于 `build_es.py --clean`：不保留 prf 里保存的会话、ATIS、最近文件，并删掉各区的 `.rwy` 跑道选择）。发布的压缩包里没有 `tools/`，这时 `reset.bat` 改为把 `Data\Reset` 里生成时的 prf 和 ASR 原样拷回去，不需要 Python。
- 生成脚本在 EuroScope 开着时直接退出：ES 占着插件 DLL，关闭时还会把 prf 写回去。

## 重新生成

需要 Python 3.10+，无第三方依赖。

```powershell
python -X utf8 tools/build_es.py            # 九个区全部
python -X utf8 tools/build_es.py --fir ZBPE # 只生成一个区（共用文件也会重写）
tools\plugin\build.bat                      # 重编 JurinasSector.dll（需要 VS 2022 C++ 工具，先关 EuroScope）
tools\mtep\build.bat                        # 重编 MTEP.dll
```

`tools/plugin/selftest.cpp` 检查插件的数据读取和接管规则（编译命令写在文件头）。

## 资料与许可

- 航路、航路点、导航台、程序航段和跑道入口的坐标取自本机 NavData（AIRAC 2612，Navigraph，源数据 © Jeppesen ForeFlight）。该数据的许可只授予订阅者个人，**生成的 sct/ese 不要公开发布**。
- 仅供模拟飞行，不得用于真实运行。
