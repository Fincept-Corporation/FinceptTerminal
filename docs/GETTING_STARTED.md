# Build Fincept Terminal from source: C++20, Qt6 and Python

This guide is for developers who want to build and change Fincept Terminal, an open-source financial terminal written in C++20 and Qt6 with embedded Python. Only want to use the app? Follow the [install guide](guides/install-fincept-terminal-windows-mac-linux.md).

---

## Quick Setup

### 1. Tools

| Tool | Version | Notes |
|---|---|---|
| **C++ compiler** | MSVC 19.40+ (Visual Studio 2022 17.10+), GCC 12.3+ or Apple Clang 15+ | On Windows, choose the "Desktop development with C++" workload |
| **CMake** | 3.27.7 | [cmake.org](https://cmake.org/download/) |
| **Ninja** | 1.11.1 | [releases](https://github.com/ninja-build/ninja/releases) |
| **Qt** | 6.8.3 exactly | [Qt Online Installer](https://www.qt.io/download-qt-installer): MSVC 2022 64-bit, gcc_64 or macOS |
| **Python** | 3.11.9 | [python.org](https://www.python.org/downloads/release/python-3119/) |

Other versions are not supported.

### 2. Linux and macOS: one command

```bash
git clone https://github.com/Fincept-Corporation/FinceptTerminal.git
cd FinceptTerminal
./setup.sh        # installs the tools and Qt, then builds
```

### 3. Windows, or a manual build

Open **Developer PowerShell for VS 2022**. A normal PowerShell window does not find the compiler.

```powershell
git clone https://github.com/Fincept-Corporation/FinceptTerminal.git
cd FinceptTerminal/fincept-qt
$env:QT_DIR = "C:\Qt\6.8.3\msvc2022_64"      # only if Qt is not in its default folder
cmake --preset win-release
cmake --build --preset win-release
.\build\win-release\FinceptTerminal.exe
```

On Linux and macOS use the presets `linux-release` and `macos-release`. To keep your Qt path for good, copy `CMakeUserPresets.json.example` to `CMakeUserPresets.json` and edit it.

### 4. Check that it runs

Sign in with a free Fincept account, open **Markets** and look up `AAPL` in **Equity Research**.

---

## Where things are

| Folder | Content |
|---|---|
| `fincept-qt/src/screens/` | The screens; they only draw the interface |
| `fincept-qt/src/services/` | Fetching, caching and calculations |
| `fincept-qt/src/trading/brokers/` | Broker integrations |
| `fincept-qt/src/mcp/` | MCP server and its tools |
| `fincept-qt/src/ui/` | Theme, widgets, tables and charts |
| `fincept-qt/scripts/` | Python data connectors, analytics and AI agents |

A screen asks a service, the service calls an API or runs a Python script through `PythonRunner`, and the result comes back as a Qt signal. Details: [Architecture](ARCHITECTURE.md).

---

## Your first contribution

| Idea | Start here |
|---|---|
| Fix unclear documentation | Any `.md` file |
| Add a data connector | Copy the pattern of `scripts/yfinance_data.py`: arguments in, JSON out. See the [Python guide](PYTHON_CONTRIBUTOR_GUIDE.md) |
| Add a screen | New folder in `src/screens/`, add the `.cpp` to `SCREEN_SOURCES` in `CMakeLists.txt`, register it in `src/app/WindowFrame_Setup.cpp`. See the [C++ guide](CPP_CONTRIBUTOR_GUIDE.md) |
| Add a broker | Follow a broker in `src/trading/brokers/` |

Read the [contribution policy](../.github/CONTRIBUTING.md) first: a pull request needs an approved issue.

---

## Troubleshooting

**CMake cannot find Qt6.** Set `QT_DIR`, or pass `-DCMAKE_PREFIX_PATH="/path/to/Qt/6.8.3/<kit>"`.

**Windows: `Cannot open include file: 'stddef.h'`.** You are not in the Developer PowerShell for VS 2022.

**Linux: OpenGL errors.** `sudo apt install libgl1-mesa-dev libglu1-mesa-dev`

**The build is very slow or freezes the computer.** It ran out of memory.

- Keep at least 5 GB of RAM free. The last link step alone needs 3 to 4 GB.
- The build limits itself to your RAM. Do not force a large `-j`. To lower the limit, configure with `-DFINCEPT_MAX_COMPILE_JOBS=2`.
- On Windows, exclude the repository folder from Microsoft Defender's real-time scan.

---

## Help

[Issues](https://github.com/Fincept-Corporation/FinceptTerminal/issues) · [Discussions](https://github.com/Fincept-Corporation/FinceptTerminal/discussions) · [Discord](https://discord.gg/ae87a8ygbN) · [support@finceptterminal.ai](mailto:support@finceptterminal.ai) · [Back to Fincept Terminal](../README.md)
