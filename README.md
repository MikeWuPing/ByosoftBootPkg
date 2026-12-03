# byosoft炫酷BIOS启动画面（Minimax M4编写）

[English](#english) | 简体中文

![BYOSOFT UEFI 开机动画](byosoft_boot_960x540.gif)

把 BYOSOFT 的 8 秒开机动画做成 OVMF 的开机画面。QEMU 启动时不再显示 TianoCore 的静态 Logo，而是依次播放：扫描线逐行点亮字标轮廓 → 像素块聚合成形 → 底部进度条 → 高光扫过。

## 这是什么

`Drivers/ByosoftLogoDxe` 是一个 UEFI DXE 驱动。它发布 `EDKII_PLATFORM_LOGO_PROTOCOL`——OVMF 原版 `BootLogoLib` 取开机画面用的正是这个钩子——所以只要在平台 DSC/FDF 里用它顶替 `MdeModulePkg/Logo/LogoDxe.inf`，开机画面就换成了它。

- **GUI 底层**：LVGL v9，移植层来自 [MikeWuPing/UEFI_LVGL](https://github.com/MikeWuPing/UEFI_LVGL)（包名 `LvglPkg`）。驱动用 `LvglPortInit()` 建显示、用 `lv_canvas` 作画布，刷新走 `LvglUefiPort` 的 GOP flush。
- **全程序化**：字标是手写的 8×11 点阵（329 个像素块、386 条轮廓边），没有字体，也没有图片素材。随机数用固定种子的 mulberry32，块的起飞时间、方向、距离与 Canvas 版相同。仓库里唯一的二进制是上面这张演示 GIF。
- **时间驱动**：动画按真实时间推进，帧率高低都是 8 秒。画布按 1920×1080 的设计空间等比缩放，OVMF 落在别的分辨率时也居中正确。
- **播放方式**：`GetImage()` 里播完 8 秒，然后把最终帧作为全屏位图返回，原版 `BootLogoLib` 照常把它登记为开机画面。

## 动画时间线

| 时间 | 画面 |
|---|---|
| 0–1.5 s | 扫描线自上而下逐行点亮字标轮廓（0.37 s 时轮廓已完整），并带出整屏扫描线纹理 |
| 1.5–4 s | 329 个像素块从四周飞入聚合，轮廓退为定位线 |
| 4–7 s | 底部细进度条从左推到满 |
| 7–8 s | 一道倾斜高光扫过字标和进度条，然后定格 |

## 目录

```
ByosoftBootPkg/
├── ByosoftBootPkg.dsc                 单独编译驱动用（可选）
├── Drivers/ByosoftLogoDxe/
│   ├── ByosoftLogoDxe.inf / .c        Logo 协议、LVGL 画布、动画主循环、串口日志
│   ├── BootAnim.h / .c                动画渲染器（byosoft_boot.html 的 C 移植）
│   └── Version.h                      构建时生成
├── tools/
│   ├── Build-ByosoftBoot.ps1          递增版本 → 生成 Version.h → 编译 OVMF
│   ├── Set-ByosoftBootEnv.cmd         编译环境（WORKSPACE / PACKAGES_PATH / 工具链）
│   ├── New-BuildVersion.ps1           版本戳
│   ├── Version.h.template
│   ├── Test-AppVersion.ps1            比对串口版本戳与 expected_version.txt
│   ├── Run-QemuWatch.cmd              带窗口跑 QEMU
│   ├── Run-QemuCapture.ps1            无窗口跑 QEMU，monitor screendump 抓帧
│   └── verify_shots.py                抓帧与字标逐边、逐块核对
├── byosoft_boot.html                  动画的原始 Canvas 2D 版本（verify_shots.py 从这里读字形）
└── byosoft_boot_960x540.gif           演示
```

## 构建

前置：edk2、Visual Studio 2019、QEMU；验证脚本另需 Python 3（Pillow、NumPy）。

1. **取 LVGL 移植层**，放在本仓库同级，目录名必须是 `LvglPkg`（EDK2 按包名解析路径）：

   ```powershell
   git clone --recurse-submodules https://github.com/MikeWuPing/UEFI_LVGL LvglPkg
   ```

   把 `LvglPkg\Library\LvglLib\lv_conf.h` 里的 `LV_FONT_SIMSUN_14_CJK` 和 `LV_FONT_SIMSUN_16_CJK` 改成 `0`。开机画面用不到中文；不关的话驱动会多出约 6 MB 字体数据（关掉后是 432 KB）。

2. **改 edk2 的 OVMF 平台描述**（两处）。

   `OvmfPkg/OvmfPkgX64.dsc` 的 `[Components]`：

   ```diff
   -  MdeModulePkg/Logo/LogoDxe.inf
   +  ByosoftBootPkg/Drivers/ByosoftLogoDxe/ByosoftLogoDxe.inf
   ```

   并在 `[LibraryClasses]` 里加三条映射（`CompilerIntrinsicsLib` 是 `LvglLib` 的依赖，OVMF 默认没有）：

   ```
   LvglLib|LvglPkg/Library/LvglLib/LvglLib.inf
   LvglUefiPort|LvglPkg/Library/LvglUefiPort/LvglUefiPort.inf
   CompilerIntrinsicsLib|MdePkg/Library/CompilerIntrinsicsLib/CompilerIntrinsicsLib.inf
   ```

   `OvmfPkg/OvmfPkgX64.fdf` 的 `[FV.DXEFV]`：

   ```diff
   -INF MdeModulePkg/Logo/LogoDxe.inf
   +INF ByosoftBootPkg/Drivers/ByosoftLogoDxe/ByosoftLogoDxe.inf
   ```

3. **编译**：

   ```powershell
   powershell -ExecutionPolicy Bypass -File tools\Build-ByosoftBoot.ps1
   ```

   产物是 `Build\OvmfX64\DEBUG_VS2019\FV\OVMF.fd`。脚本默认用开发机上的路径（`D:\AIProject\edk2`、VS2019 的 MSVC 14.24、Windows SDK 10.0.22621）；换机器时先设 `BYOSOFT_EDK2`、`BYOSOFT_NASM`、`BYOSOFT_VS2019_PREFIX`、`BYOSOFT_WINSDK10_PREFIX` 再调用。

   只想单独编译驱动检查语法：`Build-ByosoftBoot.ps1 -Target Pkg`。

## 在 QEMU 里运行

带窗口看效果。动画只在启动时播一次，播完停在最终帧；关掉窗口重跑即可再看：

```powershell
tools\Run-QemuWatch.cmd
```

无窗口抓帧取证：

```powershell
powershell -ExecutionPolicy Bypass -File tools\Run-QemuCapture.ps1 -Seconds 24 -IntervalMs 200
python tools\verify_shots.py
```

QEMU 的关键参数是 `-device VGA,xres=1920,yres=1080`（让 OVMF 的 GOP 落在 1920×1080）和 `-bios OVMF.fd`。`QEMU`、`OVMF_FD` 环境变量可以覆盖默认路径。

## 验证

`verify_shots.py` 从 `byosoft_boot.html` 读出字形，逐帧核对抓到的显存快照：

- 386 条轮廓边在某一帧全部点亮；
- 最终帧 329 个像素块全部点亮，字标的横向范围和进度条满格都对得上。

结果是 PASS 才算通过。串口日志（`-serial file:...`）里会有：

```
[ByosoftBoot] APP_VERSION=1.0.0+15.2026-12-03 17:44:59
[ByosoftBoot] anim start 1920x1080 blocks=329 edges=386
[ByosoftBoot] anim done frames=148 elapsed=8060 ms draw=3123 refr=1487
```

`Test-AppVersion.ps1` 比对 `APP_VERSION=` 与 `expected_version.txt`，不一致即失败。

## 已知限制

- **QEMU 软件模拟下约 18 fps**（8 秒约 140–160 帧）。一次实测的 148 帧里，扫描线 34 帧、聚合 34 帧、进度条 69 帧、高光 11 帧，聚合和高光最慢。动画按真实时间推进，时长不受影响；真机上的帧率没有测过。
- **版本戳只写串口，不画到屏幕上**，以保持开机画面干净。
- **动画期间 BDS 被阻塞 8 秒**，这是把动画挂在开机 Logo 钩子上的必然结果。
- **动画结束后** BdsDxe 会在左上角打印 "No bootable option or device was found."（没有启动设备时的正常行为），盖在最终帧上。
- 只在 X64 + VS2019 + OVMF 上编译和验证过。

## 许可证

MIT，见 [LICENSE](LICENSE)。

---

<a id="english"></a>

## English

An 8-second BYOSOFT boot animation as the OVMF boot screen. Instead of the static TianoCore logo, a QEMU boot now plays: a scanline lighting the wordmark contour row by row, pixel blocks converging into the wordmark, a thin progress bar, and a highlight sweep.

### What it is

`Drivers/ByosoftLogoDxe` is a UEFI DXE driver. It publishes `EDKII_PLATFORM_LOGO_PROTOCOL`, the hook OVMF's stock `BootLogoLib` uses to obtain the boot logo, so replacing `MdeModulePkg/Logo/LogoDxe.inf` with it in the platform DSC/FDF replaces the boot screen.

- **GUI layer**: LVGL v9 through [MikeWuPing/UEFI_LVGL](https://github.com/MikeWuPing/UEFI_LVGL) (package name `LvglPkg`). The driver creates the display with `LvglPortInit()`, draws into an `lv_canvas`, and flushes through `LvglUefiPort`'s GOP path.
- **Fully procedural**: the wordmark is a hand-authored 8x11 cell grid (329 pixel blocks, 386 contour segments); there are no fonts and no image assets. Randomness comes from a seeded mulberry32, so block take-off times, directions and distances match the Canvas version. The only binary in the repository is the demo GIF above.
- **Time driven**: the animation advances with real time, so it lasts 8 seconds at any frame rate. Geometry lives in a 1920x1080 design space and is scaled uniformly, so it stays centred at other OVMF resolutions.
- **How it plays**: `GetImage()` plays the 8 seconds and then returns the final frame as a full-screen bitmap, which the stock `BootLogoLib` registers as the boot logo as usual.

### Timeline

| Time | What happens |
|---|---|
| 0–1.5 s | A scanline sweeps top to bottom, lighting the wordmark contour row by row (complete at 0.37 s) and revealing a full-screen raster |
| 1.5–4 s | 329 pixel blocks fly in and aggregate; the contour fades to a guide |
| 4–7 s | A thin progress bar fills from the left |
| 7–8 s | A leaning highlight sweeps across the wordmark and the bar, then holds |

### Layout

```
ByosoftBootPkg/
├── ByosoftBootPkg.dsc                 standalone build of the driver (optional)
├── Drivers/ByosoftLogoDxe/
│   ├── ByosoftLogoDxe.inf / .c        logo protocol, LVGL canvas, animation loop, serial log
│   ├── BootAnim.h / .c                the renderer (C port of byosoft_boot.html)
│   └── Version.h                      generated at build time
├── tools/
│   ├── Build-ByosoftBoot.ps1          bump version → generate Version.h → build OVMF
│   ├── Set-ByosoftBootEnv.cmd         build environment (WORKSPACE / PACKAGES_PATH / toolchain)
│   ├── New-BuildVersion.ps1           version stamp
│   ├── Version.h.template
│   ├── Test-AppVersion.ps1            compare the serial version stamp with expected_version.txt
│   ├── Run-QemuWatch.cmd              run QEMU in a window
│   ├── Run-QemuCapture.ps1            run QEMU headless and grab frames via monitor screendump
│   └── verify_shots.py                check the frames against the wordmark, edge by edge and block by block
├── byosoft_boot.html                  the original Canvas 2D animation (verify_shots.py reads the glyphs from it)
└── byosoft_boot_960x540.gif           demo
```

### Building

Prerequisites: edk2, Visual Studio 2019, QEMU; the verification script also needs Python 3 (Pillow, NumPy).

1. **Get the LVGL port** next to this repository. The directory must be named `LvglPkg` (EDK2 resolves packages by name):

   ```powershell
   git clone --recurse-submodules https://github.com/MikeWuPing/UEFI_LVGL LvglPkg
   ```

   Set `LV_FONT_SIMSUN_14_CJK` and `LV_FONT_SIMSUN_16_CJK` to `0` in `LvglPkg\Library\LvglLib\lv_conf.h`. The boot screen needs no Chinese text; leaving them on adds about 6 MB of font data to the driver (432 KB with them off).

2. **Change the OVMF platform description** in edk2 (two files).

   In `[Components]` of `OvmfPkg/OvmfPkgX64.dsc`:

   ```diff
   -  MdeModulePkg/Logo/LogoDxe.inf
   +  ByosoftBootPkg/Drivers/ByosoftLogoDxe/ByosoftLogoDxe.inf
   ```

   and add three mappings to `[LibraryClasses]` (`CompilerIntrinsicsLib` is a dependency of `LvglLib` that OVMF does not map by default):

   ```
   LvglLib|LvglPkg/Library/LvglLib/LvglLib.inf
   LvglUefiPort|LvglPkg/Library/LvglUefiPort/LvglUefiPort.inf
   CompilerIntrinsicsLib|MdePkg/Library/CompilerIntrinsicsLib/CompilerIntrinsicsLib.inf
   ```

   In `[FV.DXEFV]` of `OvmfPkg/OvmfPkgX64.fdf`:

   ```diff
   -INF MdeModulePkg/Logo/LogoDxe.inf
   +INF ByosoftBootPkg/Drivers/ByosoftLogoDxe/ByosoftLogoDxe.inf
   ```

3. **Build**:

   ```powershell
   powershell -ExecutionPolicy Bypass -File tools\Build-ByosoftBoot.ps1
   ```

   The output is `Build\OvmfX64\DEBUG_VS2019\FV\OVMF.fd`. The scripts default to the paths of the machine they were written on (`D:\AIProject\edk2`, VS2019 MSVC 14.24, Windows SDK 10.0.22621); on another machine set `BYOSOFT_EDK2`, `BYOSOFT_NASM`, `BYOSOFT_VS2019_PREFIX` and `BYOSOFT_WINSDK10_PREFIX` before calling.

   To compile only the driver as a syntax check: `Build-ByosoftBoot.ps1 -Target Pkg`.

### Running under QEMU

In a window. The animation plays once while the firmware boots and then holds the final frame; close the window and run it again to watch it:

```powershell
tools\Run-QemuWatch.cmd
```

Headless, with frame capture:

```powershell
powershell -ExecutionPolicy Bypass -File tools\Run-QemuCapture.ps1 -Seconds 24 -IntervalMs 200
python tools\verify_shots.py
```

The QEMU options that matter are `-device VGA,xres=1920,yres=1080` (so OVMF's GOP lands on 1920x1080) and `-bios OVMF.fd`. The `QEMU` and `OVMF_FD` environment variables override the defaults.

### Verification

`verify_shots.py` reads the glyphs from `byosoft_boot.html` and checks the captured framebuffer snapshots frame by frame:

- all 386 contour segments are lit in some frame;
- in the final frame all 329 pixel blocks are lit, and the wordmark extent and the full progress bar match.

Only a PASS counts. The serial log (`-serial file:...`) contains:

```
[ByosoftBoot] APP_VERSION=1.0.0+15.2026-12-03 17:44:59
[ByosoftBoot] anim start 1920x1080 blocks=329 edges=386
[ByosoftBoot] anim done frames=148 elapsed=8060 ms draw=3123 refr=1487
```

`Test-AppVersion.ps1` compares `APP_VERSION=` with `expected_version.txt` and fails on a mismatch.

### Known limitations

- **About 18 fps under QEMU software emulation** (roughly 140–160 frames in 8 seconds). In one measured run of 148 frames: 34 in the scanline phase, 34 in aggregation, 69 in the progress bar, 11 in the sweep; aggregation and sweep are the slowest. The animation is time driven, so its duration is unaffected; the frame rate on real hardware was not measured.
- **The version stamp goes to the serial port only**, not to the screen, to keep the boot screen clean.
- **BDS is blocked for the 8 seconds of the animation**, which is inherent to hooking the boot logo.
- **After the animation** BdsDxe prints "No bootable option or device was found." in the top-left corner (normal with no boot device), on top of the final frame.
- Built and verified on X64 + VS2019 + OVMF only.

### License

MIT, see [LICENSE](LICENSE).
