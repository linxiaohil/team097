# C++策略模版

在`strategy.hpp`中实现Strategy，包含bot_SDK::命名空间下的状态类型。

环境要求：
1. 使用 Python 3.9 或以上版本。
2. 使用 CMake 3.16 或以上版本。
3. 使用支持 C++17 的本地编译工具链（需将 CMake 和编译工具加入 Windows 的 PATH 环境变量）。
4. 使用 MinGW 时，工具链需包含 g++ 和 mingw32-make。

操作步骤：
在材料包根目录下运行下面的命令，可使my_bot_cpp与bot002对战，可设置生成地图的随机种子。
```
python -m engine my_bot_cpp bot002 -seed 42
```