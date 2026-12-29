# Code signing policy

Free code signing provided by [SignPath.io](https://about.signpath.io), certificate by [SignPath Foundation](https://signpath.org).

This applies to the Windows program and its installer, from the first release after 4.5.4 on. Windows then shows **SignPath Foundation** as the publisher.

## What is signed

Only files built from this repository by its [release workflow](../.github/workflows/release.yml) on GitHub: `FinceptTerminal.exe` and `FinceptTerminal-<version>-windows-x64-setup.exe`. Files of other projects inside the installer (Qt, OpenSSL, yt-dlp and others) stay as those projects publish them.

SignPath checks for every file that this workflow built it from this source code. Every release is approved by hand.

## Checking where a file comes from

From the first release after 4.5.4 on, every installer (Windows, macOS, Linux) also has a signed statement from GitHub that the release workflow built it from this repository. Check a download with the [GitHub command line](https://cli.github.com):

```
gh attestation verify <file> --repo Fincept-Corporation/FinceptTerminal
```

## Roles

- Committers and reviewers: [members of Fincept Corporation](https://github.com/orgs/Fincept-Corporation/people)
- Approver: [tilakpatel22](https://github.com/tilakpatel22)

Changes by anybody else come in as pull requests and are reviewed before they are merged.

## Privacy

The [privacy policy](https://finceptterminal.ai/privacy) says what Fincept collects. The terminal asks the data sources, brokers and AI providers you use for what you ask of them; their own policies apply. While you are signed in to a Fincept account, the terminal also reports to Fincept how it is used: the time spent on each screen, facts about the device and counts of errors.

## Uninstalling

Windows: **Settings › Apps › Installed apps › Fincept Terminal › Uninstall**.

## Reporting a problem

If a signed file looks wrong to you, write to [support@finceptterminal.ai](mailto:support@finceptterminal.ai) or to SignPath at [support@signpath.io](mailto:support@signpath.io).
