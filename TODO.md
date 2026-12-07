# TODO

## CAN Discord 插件

- [ ] 在 https://discord.com/developers/applications 新建一个 Discord 应用（应用名就是 Discord 上显示的标题，例如 `CAN`），把 Application ID 填进 `Data/Plugins/CANDiscord/CANDiscord.txt` 的 `client_id`。
- [ ] 在装了 Visual Studio 2022（C++ 工作负载）的机器上运行 `tools\discord\build.bat`，生成 `Data\Plugins\CANDiscord\CANDiscord.dll`（先关 EuroScope）。
- [ ] 把插件加进 9 个情报区的 prf（和 `Data/Reset` 里的副本），并加进 `tools/build_es.py` 的 `PLUGINS`。也可以先在 EuroScope 的 OTHER SET → Plug-ins 里手动加载试用。
- [ ] 连上 CAN 后确认 Discord 状态显示正常：Controlling with CAN、呼号 · 频率、CAN 图标、上线时长；`.discord` 能开关。
