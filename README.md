# 倒计时壁纸控制器

使用 C++、Win32、GDI+ 和 WinHTTP 编写的轻量级 Windows 壁纸工具（程序不到1MB）。程序按“目标日期 − 今天”的剩余天数匹配图片文件名，将图片合成到画布后设置为系统壁纸，并常驻托盘按日更新。

本项目使用DeepSeek-V4-flash + Codex生成。

## 应用截图

![image-1](docs/assets/image-1.png)
![image-2](docs/assets/image-2.png)
![image-3](docs/assets/image-3.png)

## 使用

1. 在“轮换”页选择包含倒计时图片的文件夹，并设置目标日期。
2. 图片文件名需包含当前剩余天数，例如 `23.jpg`、`倒计时23天.png`、`还有二十三天.jpg`。
3. 在“前景”页调整缩放、偏移、透明度、阴影颜色与强度、圆角，以及倒影的透明度、模糊和渐隐效果。
4. 在“背景”页选择纯色、必应随机壁纸或手动图片。每次点击换图都会请求新的随机图片，也可设成每天自动更换。
5. 右侧预览会随参数实时更新；使用“立即应用到桌面”生成壁纸。
6. 关闭窗口会隐藏到托盘；单击托盘图标会打开托盘菜单，可从菜单重新打开设置。
7. 勾选“随 Windows 启动”后，程序以隐藏窗口方式启动并在启动时应用当天壁纸。
8. 首次启动使用最小窗口高度，之后拖动调整的窗口尺寸会被记住。

配置、日志和缓存分别保存在 EXE 同目录下的独立文件夹：

```text
config/
  config.json
logs/
  wallpaper_controller.log
cache/
  wallpaper_output.png
  bing_cache_YYYYMMDD_HHMMSS_*.jpg
```

旧版本放在程序根目录的配置、日志和缓存会在启动时自动迁移。缓存目录会保留当前必应图片和最新输出壁纸，并清理不再使用的历史缓存与临时文件。

## 匹配规则

- 阿拉伯数字按连续数字整体读取。例如 `2026-12-31_23.jpg` 中的 `23` 会匹配倒计时 23 天。
- 汉字数字支持 `零〇一二两三四五六七八九十百千万`，包括 `二十三`、`一百零五` 等写法。
- 数字附近的“天、日、倒计时、剩余、days”会提高该数字的匹配优先级。
- 目标日期当天按 0 天匹配；目标日期已过时也按 0 天匹配，并在状态卡中提示。
- 当前仅处理所选文件夹中的图片，不递归进入子文件夹。

## 必应背景

- “换一张必应背景”优先请求 `api.bimg.cc/random`，请求尺寸跟随主显示器分辨率。
- 从托盘菜单选择“换一张必应壁纸”时，新背景下载完成后会立即生成并应用壁纸。
- 随机接口不可用时自动回退到 `bing.com/HPImageArchive.aspx` 的每日图片。
- 网络完全不可用时继续使用最后一次成功缓存；没有缓存时保留纯色背景。

## 备注

- 壁纸生成尺寸为当前主显示器分辨率，采用“填充”模式。
- 模糊、阴影、圆角和倒影由程序内置的轻量图像算法完成，不依赖 OpenCV 或其他图片 DLL。

## 构建

需要 Visual Studio 2022 的“使用 C++ 的桌面开发”组件和 CMake。

```powershell
cmake --preset vs2022-x64
cmake --build --preset release
```

也可以直接运行 `tools\build.cmd`，脚本会依次配置、编译 Release、运行测试并输出到 `dist`：

```powershell
tools\build.cmd
tools\build.cmd -SkipTests
tools\build.ps1 -SkipTests -SkipInstall
```

生成文件：

```text
build/bin/Release/WallpaperController.exe
```

运行时使用 Windows 自带组件和静态 MSVC 运行库，不需要额外 DLL。

运行核心测试：

```powershell
ctest --test-dir build -C Release --output-on-failure
```

## 持续集成

- `Build`：每次分支推送时构建 Release 并上传程序；推送标签时额外创建草稿 Release，并以 `WallpaperController-<tag>.exe` 附加构建程序。
- `Build PR`：拉取请求打开、更新或重新打开时构建并测试，同时上传 PR 构建产物。

两个工作流固定使用 `windows-2022` 镜像，以确保 CMake 的 `Visual Studio 17 2022` 生成器始终可用。
