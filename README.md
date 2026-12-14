# SayCraft 聊天造物

Sugarat ESP32-S3 圆屏徽章的语音交互固件。说出想法，SayCraft 可以生成计时器、清单、小游戏和可拖动的 3D 场景。界面由 PocketJS 渲染，应用脚本由 QuickJS-NG 执行。

本仓库是社区玩法 77 的 PocketJS 开发源码快照，构建版本为 2.1.8。它包含应用、适配层、资源和构建脚本。启动器需单独安装。请勿将构建产物当作可公开分发的源码。

- [固件入口、场景接口和测试说明](firmware-plays/stage1/saycraft-pocketjs/README.md)
- [Sugarat 显示和触控适配层](firmware-plays/pocketjs/devices/sugarat/)
- [风车 3D 示例](firmware-plays/stage1/saycraft-pocketjs/windmill.js)

## 构建

在 macOS 或 Linux 上启用 ESP-IDF 5.5.4 和 Espressif Xtensa Rust 1.97.0.0（rustup 工具链名为 esp）。准备 Python 3、Pillow、rsync 和 patch。首次构建需要访问 Rust 和 Espressif 的依赖源，或事先准备相应缓存。

1. 下载 [PocketJS 源码](https://github.com/pocket-nexus/pocketjs/tree/614a4c26368a41df9e8a87500863a75baba841a6)，将包含 engine 的目录设为 POCKETJS_DIR。
2. 解压 [Espressif QuickJS-NG 0.14.0](https://components.espressif.com/components/espressif/quickjs-ng/versions/0.14.0/readme)，将同时包含 CMakeLists.txt 和 quickjs-ng/quickjs.h 的组件目录设为 QUICKJS_DIR。
3. 在仓库根目录运行以下命令。密钥从终端隐藏输入，默认使用 MiniMax 国际区。中国区请把 intl 改为 cn，并使用对应区域的密钥。

```sh
export SAYCRAFT_MINIMAX_REGION=intl
python3 -c 'import getpass,os,runpy; os.environ["MINIMAX_API_KEY"]=getpass.getpass("MiniMax API key: "); runpy.run_path("firmware-plays/stage1/saycraft-agent/tools/configure_key.py",run_name="__main__")' --region "$SAYCRAFT_MINIMAX_REGION"
firmware-plays/stage1/saycraft-pocketjs/build.sh \
  "$POCKETJS_DIR" "$QUICKJS_DIR" "$PWD/out"
```

构建脚本在输出目录中复制基础源码并应用 PocketJS 补丁。请从上述脚本构建，保留仓库的相对目录结构。若 ESP-IDF 的 Python 环境没有 Pillow，请把 SAYCRAFT_ASSET_PYTHON 设为已安装 Pillow 的 Python 解释器路径。

**请保护自己的密钥。** 本仓库不提供 MiniMax 密钥。配置工具只在本地生成被 Git 忽略的私有头文件。密钥会编入应用镜像。请勿分享该文件、构建目录、ELF 或使用真实密钥编译的固件。

通过兼容的 Sugarat 启动器将 out/saycraft-pocketjs.bin 安装到空间足够的应用槽。保留原有分区表和启动器。设备从启动器读取已保存的 Wi-Fi 配置。

## Source and licenses

This snapshot builds the PocketJS version of SayCraft for the Sugarat ESP32-S3 badge. See the [English firmware guide](firmware-plays/stage1/saycraft-pocketjs/README.md). Supply your own regional MiniMax key locally and keep the resulting firmware private.

See [LICENSE](LICENSE), [NOTICE](NOTICE) and [component notices](notices/). Third-party code, fonts and artwork retain their respective licenses, including [PocketJS](firmware-plays/stage1/saycraft-pocketjs/PocketJS-LICENSE.txt), [QuickJS](firmware-plays/stage1/saycraft-agent/QuickJS-LICENSE.txt) and [StopWatch artwork](firmware-plays/stage1/saycraft-pocketjs/assets/stopwatch/LICENSE).
