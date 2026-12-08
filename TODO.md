# TODO

## CAN Discord 插件

- [x] 在 https://discord.com/developers/applications 新建一个 Discord 应用（应用名就是 Discord 上显示的标题，例如 `CAN`），把 Application ID 填进 `Data/Plugins/CANDiscord/CANDiscord.txt` 的 `client_id`。
- [x] 编译 `Data\Plugins\CANDiscord\CANDiscord.dll`：`tools\discord\build_clang.bat`（clang-cl，不需要 Visual Studio）或 `tools\discord\build.bat`（VS 2022），先关 EuroScope。
- [x] 把插件加进 9 个情报区的 prf（和 `Data/Reset` 里的副本），并加进 `tools/build_es.py` 的 `PLUGINS`。也可以先在 EuroScope 的 OTHER SET → Plug-ins 里手动加载试用。
- [ ] 连上 CAN 后确认 Discord 状态显示正常：第一行席位 · 频率，第二行"N in range · N tracked"，CAN 图标、上线时长；`.discord` 能开关。
