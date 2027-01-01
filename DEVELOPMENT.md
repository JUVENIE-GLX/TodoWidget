# TodoWidget 开发文档

## 运行入口

仓库根目录的 [TodoWidget.exe](TodoWidget.exe) 是 Windows x64 原生版，源码入口为 [native/main.cpp](native/main.cpp)。程序使用 Win32 窗口及标准 EDIT 输入控件，已在 Windows 11 x64、150% 缩放下验证。构建后可运行 `build\native\TodoWidget.exe`，或通过 `-Install` 更新根目录的 EXE。仓库保留了 Python / pywebview 原版源码及其运行库，原版 EXE 可从 [升级前的提交](https://github.com/JUVENIE-GLX/TodoWidget/blob/3084d58b718aa33fc3d19e7ba9edcb7b20e1cc13/TodoWidget.exe) 获取。

| 路径 | 职责 |
| --- | --- |
| `native/main.cpp` | 程序入口、按数据目录限制单实例、再次启动时唤回窗口 |
| `native/window.hpp` | 输入法、编辑、拖拽、滚动、托盘、置顶、窗口设置、计时和退出 |
| `native/view.hpp` | 尺寸计算、可见行、命中测试和菜单 |
| `native/drawing.hpp` | 局部双缓冲、文字、圆角、阴影及复杂文字排版 |
| `native/model.hpp` | 数据校验、继承、去重、排序及 JSON 快照 |
| `native/storage.hpp` | 文件读写、外部变更检测、后台写入顺序与刷新 |
| `native/app.rc`、`native/app.manifest` | 原图标、版本信息和逐显示器 DPI 感知 |
| `native/tests.cpp` | 日期、列表操作、Unicode、并发提交和异常文件测试 |
| `native/build.ps1` | 编译、测试和可选安装 |
| `native/THIRD_PARTY_NOTICES.md` | 第三方组件许可 |

## 构建及部署

本机使用 MinGW-w64 x64 的 g++ 8.1 和 windres，以及 C++17。编译工具优先从 PATH 查找，也可以通过 `-CompilerDirectory` 指定。首次构建使用 Python 和 pip 将 `nlohmann_json==3.12.0` 头文件装入项目的 `build/native/deps`。已准备头文件时，可以传入 `-IncludeDirectory`，其下应有 `nlohmann/json.hpp`。

```powershell
.\native\build.ps1 -Test
.\native\build.ps1 -Test -Install
```

第一条命令只生成测试程序和待发布 EXE。第二条在测试通过且根目录的主程序已退出时，用同卷文件替换更新根目录 EXE，上一版保存在 `build/native/previous-*.exe`。单独备份原版后再清理构建目录。安装步骤不会把编译机上的 JSON 装进程序。发布时同时保留许可文件。

## 窗口和渲染

三档逻辑尺寸为 280 × 420、340 × 540、420 × 660。按显示器 DPI 转换成物理像素，文字缩放限制为 0.8 至 1.2 倍。窗口使用 Win32 置顶和无标题栏样式，优先采用 DWM 圆角，系统不支持时使用窗口区域。

列表按现有顺序显示。高度表初始估算为单行，通过前缀和二分查找可见区域。只测量并绘制可见行。定位底部时从末行反向排版，以支持连续的多行文本。拖拽命中只检查当前可见行。短列表编辑只重绘有内容的区域，单独更新时钟时只重绘时钟。

常见单行中文和英文使用 GDI。多行、复杂文字和彩色表情按需启用 DirectWrite 和 Direct2D。窗口静置时释放临时像素缓冲。删除旧版每次操作都重建整个列表并重播入场动画的行为。标题区空白处的拖动交给系统处理。编辑控件按需创建并复用，输入法组字期间跳过提交快捷键。

## 数据契约

数据目录优先为 EXE 同级的 `_internal`，仅在该目录不存在时使用 EXE 目录。旧版源码模式可能在项目根目录生成同名 JSON，迁移前请核对路径。待办和设置文件均由程序在本地生成，不纳入版本控制。

```json
{
  "2026-12-31": [{"text": "历史待办", "done": false}],
  "2027-01-01": []
}
```

- 使用 Windows 本地日期。首次启动、恢复以及跨过午夜时检查日期。只有缺少当天键时才从最近的历史日期继承未完成项。空数组表示当天已清空。
- 延续原版加载时按文字保留第一条的规则。移除历史日期中的完成项和空历史日期，保留未来日期。编辑时保留任务已有的附加字段。
- 新事项和取消勾选的事项插到首条完成项之前。勾选完成移至末尾。拖动时遵循手动指定的位置。
- `todo_settings.json` 继续使用 `size`、`x`、`y`，坐标以逻辑像素保存。恢复时保证窗口标题区域可见。

## 保存和故障处理

日期不变时复用已编码的历史记录和未改动的条目。完整 JSON 快照仍会随数据量增长，避免把全量数据传过浏览器桥接接口。每次操作先更新内存和可见列表，后台单写入者顺序提交，繁忙时只保留最新待写快照。

每次写入先在相同目录创建独立临时文件，写完后原子替换目标。连续编辑结束 750 毫秒后合并执行一次 `FlushFileBuffers`，最小化、休眠和正常退出时也会请求刷新。正常关闭等待待写快照完成。强杀程序可能损失尚未提交的最后几笔更改，并可能留下临时文件。应用崩溃测试不等同于断电测试。

读取非法 JSON 时停止启动并保留原文件。目标时间戳或大小变化时停止覆盖。遇到文件临时占用时短暂重试。若写入持续失败，窗口显示重试提示。检测到外部修改时关闭窗口，可选择写出 `todo_recovery_*.json`，原文件保持原样。

## 回归检查

`-Test` 在构建目录用临时 JSON 测试跨年、清空后重启、去重、未知字段、勾选与排序、只读及冲突文件，并覆盖 1,501 次快速提交和退出等待。渲染测试按 96、120、144、192 DPI 和三档窗口尺寸组合，逐像素比较局部重绘和完整重绘，检查复选框、删除按钮与菜单的点击区域。

界面回归应使用独立副本和合成数据，至少覆盖三档尺寸、置顶、双击编辑、Esc、失焦、拖动、三种清空、最小化与恢复、关闭重启及长列表滚动。测试前后应核对原数据文件摘要。

## 原版维护

`todo_widget.py`、`todo_widget.html`、`TodoWidget.spec` 和 `_internal` 中原有的 Python 3.12、WebView2 依赖按原样保留。只有维护旧版时才使用原有 spec。该配置会打包根目录的 `todo_data.json` 和 `todo_settings.json`。请在独立目录将这两个文件初始化为 `{}`，避免打包个人数据或覆盖当前的 `_internal`。

```powershell
python -m PyInstaller .\TodoWidget.spec --distpath .\build\legacy-dist --workpath .\build\legacy-work --clean
```

回退时先退出待办，备份当前 EXE 和数据，然后只将备份的原版 `TodoWidget.exe` 放回根目录。原 Python 运行库仍在原位置。不要同时运行两个版本写入同一组文件。
