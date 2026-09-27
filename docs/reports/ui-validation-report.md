# UI 验证报告

验证日期：2026-09-24

## 一、仓库测试数据

当前GitHub `main`分支中的测试数据为：

```text
data/sample/sample.osm
```


## 二、浏览器交互界面验证


已验证的功能包括：

- 选择本地OSM文件；
- 解析node、way、relation和标签；
- 显示解析进度和状态；
- 显示节点数、路径数和关系数；
- 显示标签分布Top 20；
- 显示元素类型占比；
- 显示元素抽样表；
- 错误XML能正确停止解析并显示错误；
- 选择新文件并重新解析时，旧统计会被清除；
- 解析完成后，统计卡片、标签条形图和文件信息会同步更新。

### 仓库样例 `sample.osm` 验证

```text
节点数:4
路径数:1
关系数:1
标签键:5
标签总数:9
浏览器界面解析耗时约:20.9ms
结果:通过
```

标签分布结果：

```text
highway:3
name:3
amenity:1
landuse:1
type:1
```

###10万节点性能验证


临时文件规模：

```text
节点数:100,000
路径数:5,000
关系数:50
文件大小:8.3 MB
```

浏览器UI验证结果：

```text
节点数:100,000
路径数:5,000
关系数:50
解析耗时:1342.3 ms
标签键数量:5
结果:通过
```

编译后的 `osm_cli` 验证结果：

```text
节点数:100,000
路径数:5,000
关系数:50
处理耗时:1665 ms
峰值内存:43.60 MB
结果:通过
```

10万节点解析时间低于5秒，满足当前阶段的性能要求。

## 三、QML静态检查

三个QML文件已使用Qt 6的`qmllint`完成检查。

检查结果：

- `OverviewPage.qml`：未发现语法错误、缺失属性或未解析类型；
- `TagsPage.qml`：未发现语法错误、缺失属性或未解析类型；
- `Main.qml`：未发现语法错误或缺失属性。独立检查时提示无法导入 `OSMWorkbench`，这是因为当时项目 QML 模块尚未构建，属于预期结果。

## 四、Qt编译验证

安装Qt 6.10.1后，项目已使用以下工具链成功配置和编译：

```text
Visual Studio Community 2026
MSVC 14.51
CMake 4.3.1
Ninja 1.13.2
Qt 6.10.1 MSVC 2022 64 位
```

成功生成的程序：

```text
osm_workbench.exe
osm_cli.exe
```

新增QML文件已经成功编译进`OSMWorkbench`QML 模块。

GUI 已使用`QT_QPA_PLATFORM=offscreen`成功启动，标准输出和错误输出中没有出现 QML 语法、属性绑定或运行时错误。

## 五、自动化测试

CTest 测试结果：

```text
100% tests passed, 0 tests failed out of 5
```

全部通过的测试为：

```text
tst_model
tst_xmlparser
tst_io
tst_stats
cli_stats_smoke
```

在移除Qt和Visual Studio的`PATH`后，直接运行`tst_stats.exe`也能正常返回0，证明相关Qt和MSVC调试运行库已经正确部署到测试程序目录。

## 六、验证结论

- 仓库真实测试数据解析结果正确；
- 文件选择、解析、进度、统计、标签分布和元素抽样功能正常；
- 10 万节点数据解析性能达标；
- QML 文件能够成功编译并进入 QML 模块；
- GUI、CLI 和全部自动化测试均通过；
- Qt 开发环境、CMake 配置和调试运行库问题已经解决。