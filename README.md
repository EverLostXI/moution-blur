# MouseBlur

让快速移动的光标沿实际轨迹产生柔和的动态模糊，停下来时恢复清晰。Windows 和 Linux 共用一个 C 语言渲染核心，每次沿快门曝光时间采样 64 次，将颜色和透明度一起累加。

[下载最新版本](https://github.com/EverLostXI/moution-blur/releases/latest) · [查看构建状态](https://github.com/EverLostXI/moution-blur/actions)

## Windows x64

Windows 10 1703 及以上或 Windows 11。下载 **MouseBlur.exe** 并运行。文件未签名，Windows 可能显示安全提示。可用 PowerShell 的 `Get-FileHash .\MouseBlur.exe` 对照同一 Release 的 SHA256SUMS.txt。

| 操作 | 效果 |
| --- | --- |
| 单击托盘图标、再次运行程序或按 Ctrl+Alt+B | 暂停或启用 |
| 右键托盘图标 | 选择快门角度或退出 |
| 在程序目录执行 `.\MouseBlur.exe --quit` | 请求退出 |

Windows 版仍在试验中。程序用 Raw Input 接收鼠标移动通知，以桌面坐标绘制穿透点击的分层窗口。仅在移动时通过系统放大 API 隐藏原生光标，停止后交回系统。第二个同名进程负责在主程序退出或失去响应时恢复光标。快捷键被占用时请使用托盘。请避免与系统放大镜或其他光标替换工具同时使用。

如需本机编译，请安装 Visual Studio 2022 的 C++ 桌面开发工具和 Windows SDK。从仓库根目录在 x64 开发人员命令提示符下运行以下命令。

```bat
windows\build.cmd
start /wait MouseBlur.exe --test
echo %ERRORLEVEL%
```

返回 0 表示通过。自测会检查曝光算法、光标图像转换、透明窗口和守护进程启动，期间不会隐藏系统光标。

## Linux X11

适合开启合成的 Cinnamon X11 桌面。在 Linux Mint 或 Ubuntu 上，解压源码包后进入目录执行以下命令。

```sh
sudo apt install build-essential libx11-dev libxfixes-dev libxi-dev python3-gi python3-cairo gir1.2-gtk-3.0 gir1.2-xapp-1.0
./build
./MouseBlur
```

运行 `./launcher` 可在当前目录生成 MouseBlur.desktop。移动文件夹后重新生成。最小化窗口后继续运行，关闭窗口或从托盘退出即可恢复系统光标。

```sh
./MouseBlur --toggle
./MouseBlur --on
./MouseBlur --off
./MouseBlur --status
./MouseBlur --quit
```

Linux 版通过 XInput2 移动事件触发重绘，用 XFixes 临时隐藏原生光标。控制程序监测绘制进程的心跳。X11 连接断开时服务器会释放隐藏请求。原生 Wayland 桌面不在支持范围内。

## 调节与限制

- 角度小，光标更锐利。角度大，运动更柔和。180° 对应半帧曝光，在 60 Hz 下约为 8.3 ms。Linux 版按 60.05 Hz 计算，Windows 版使用主显示器报告的刷新率。
- 透明窗口经过桌面合成，可能有视觉延迟。独占全屏、锁定指针、动画光标和多屏混合刷新率可能影响显示。超过 96×96 像素的光标不参与渲染。
- 两个平台均不改写鼠标主题或添加开机启动项。退出后可删除程序目录。

## 发布

推送到 main 时，GitHub Actions 在 Linux 和 Windows 分别构建和自测。推送形如 `v1.0.1` 的新标签时，两项检查都成功后才发布 Release，附上 Windows 可执行文件、Linux 源码包和 SHA-256 校验值。发布前请先更新 RELEASE.md。
