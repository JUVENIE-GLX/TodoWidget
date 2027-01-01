# TodoWidget 桌面待办

TodoWidget 是一款适用于 Windows x64 的置顶待办小工具。新版使用 C++ 和 Win32，按需绘制可见事项，在本地 JSON 文件中保存待办和窗口设置。

## 下载与更新

[下载 TodoWidget.exe](https://raw.githubusercontent.com/JUVENIE-GLX/TodoWidget/refs/heads/master/TodoWidget.exe) · Windows x64 · 2.0.0 · 375 KiB

- **首次使用**　把下载的 `TodoWidget.exe` 放到有写入权限的独立文件夹中，双击即可运行。再次打开可唤回已有窗口。运行时无需安装 Python 或编译工具。
- **从旧版升级**　点击红色按钮退出待办，备份原文件夹。只替换原位置的 `TodoWidget.exe`，保留 `_internal` 文件夹中的待办和设置。原桌面快捷方式可继续使用。

本版 EXE 未做代码签名。可用 PowerShell 命令 `Get-FileHash .\TodoWidget.exe -Algorithm SHA256` 核对下载文件的 SHA-256。

```text
97926AEA5BB4D7FB036AA11123EC06A9CE6433E054FBC53192E1EBB57451C3C6
```

## 日常使用

- 在输入框中输入待办，按 Enter 或点加号添加。新事项放在已完成项之前。
- 单击左侧圆圈切换完成状态。完成项移到末尾，取消完成后移回待办区。
- 双击文字编辑。Enter 或失去焦点时保存，Esc 取消。按住文字拖动可调整顺序。
- 鼠标移到事项上，点右侧的 × 删除。右上角“清空”菜单可分别清空已完成、未完成或全部事项。
- 红色按钮关闭，黄色按钮切换小、中、大三档，绿色按钮最小化。可从任务栏、托盘或桌面快捷方式恢复。
- 拖动标题或空白处移动窗口，拖动边缘调整大小。退出后保留位置及所选尺寸档位。
- 每天首次进入时继承最近一天未完成的待办。手动清空后，当天重新打开仍然为空。

## 数据和备份

程序优先读取 `_internal` 文件夹中的 `todo_data.json` 和 `todo_settings.json`。没有 `_internal` 文件夹时，这两个文件保存在 EXE 旁边。迁移时先退出程序，再复制 EXE 和这两个 JSON 文件，保持原有目录层级。

如果窗口底部出现保存失败提示，先检查磁盘空间和文件占用情况，再点击提示重试。遇到其他程序改写文件时，关闭窗口可选择把内存中的列表另存为恢复副本。

## 从源码运行

源码在 [native](native/)。如需自行编译，请准备支持 C++17 的 MinGW-w64（含 g++ 和 windres）以及带 pip 的 Python 3，在项目根目录用 PowerShell 执行以下命令。

```powershell
.\native\build.ps1 -Test
.\build\native\TodoWidget.exe
```

构建目录下的程序使用独立的数据文件。要将构建结果装到项目根目录，先退出待办，再执行 `.\native\build.ps1 -Test -Install`。脚本会备份原 EXE，保留待办和设置。

原版 Python、HTML、PyInstaller 配置和运行库仍保留用于维护和回退。构建依赖、验证方式和数据规则见 [开发文档](DEVELOPMENT.md)。随程序分发的第三方组件许可见 [第三方声明](native/THIRD_PARTY_NOTICES.md)。
