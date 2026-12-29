# Install Fincept Terminal on Windows, macOS and Linux

This guide shows how to download, install and start Fincept Terminal, the free open-source financial terminal. It takes a few minutes and needs no coding.

## Download

Get the newest version from the [releases page](https://github.com/Fincept-Corporation/FinceptTerminal/releases/latest). Only download from this repository, because copies on other sites are not ours.

| System | File | Install |
|---|---|---|
| **Windows 10 and 11** (x64) | `…-windows-x64-setup.exe` | Run the installer |
| **macOS** (Apple Silicon) | `…-macos-arm64-setup.dmg` | Open it and drag the app to Applications |
| **Ubuntu 22.04+, Debian 12+** | `…-linux-x64.deb` | `sudo apt install ./FinceptTerminal-*.deb` |
| **Other Linux** (Fedora, Arch, openSUSE) | `…-linux-x86_64.flatpak` | `flatpak install --user ./FinceptTerminal-*.flatpak` |

## First start

1. **Create a free account** and sign in. Email or Google both work.
2. **Let the setup run.** It installs its own Python and the market data libraries (about 100 MB). Your system Python is not touched.
3. **Choose the full analytics libraries** if you want backtesting, AI agents and machine learning. You can add them later in **Settings › Python Env**.

## How to use it: five things to try

| Try | Where |
|---|---|
| Look up a stock | **Equity Research**, then type `AAPL` or `SHOP.TO` |
| Build a home screen | **Dashboard**, then add widgets |
| Ask an AI about a company | Add a key in **Settings**, then open **AI Chat** |
| Test a strategy | **[Backtesting](backtesting-paper-trading-software.md)** |
| Practise without money | **Equity Trading** in paper mode |

The full [manual](https://finceptterminal.ai/manual) covers the terminal screen by screen. It is written for the Enterprise edition, so some pages describe features that the open build does not have.

## Questions

**Does it work on an Intel Mac?** There is no ready-made download for Intel Macs.

**Do I need API keys?** Not to start. Yahoo Finance and 144 other connectors need none.

**How do I update?** Install the newer version over the old one. Your data stays.

**Something fails?** Search the [issues](https://github.com/Fincept-Corporation/FinceptTerminal/issues) or ask on [Discord](https://discord.gg/ae87a8ygbN).

**Want to build it yourself?** See the [developer setup](../GETTING_STARTED.md).

[Back to Fincept Terminal](../../README.md) · [Bloomberg Terminal alternative](bloomberg-terminal-alternative.md) · [Free stock market data](free-stock-market-data-api-python.md)
