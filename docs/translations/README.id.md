# Fincept Terminal: alternatif Bloomberg Terminal gratis dan open source

**Fincept Terminal** adalah terminal keuangan gratis dan open source untuk Windows, macOS, dan Linux. Satu aplikasi desktop untuk analisis saham, riset AI, backtesting, paper trading dan live trading, penilaian harga opsi, risiko portofolio, serta data ekonomi.

[**Unduh**](https://github.com/Fincept-Corporation/FinceptTerminal/releases/latest) · [Panduan instalasi](../guides/install-fincept-terminal-windows-mac-linux.md) · [Enterprise](https://finceptterminal.ai/enterprise) · [Discord](https://discord.gg/ae87a8ygbN) · [English](../../README.md)

![Dashboard Fincept Terminal, aplikasi analisis saham PC](../../images/Dashboard.png)

## Apa saja yang bisa dilakukan

| Kebutuhan | Yang tersedia | Panduan |
|---|---|---|
| Aplikasi analisis saham gratis | Laporan keuangan perusahaan, valuasi DCF, screener saham, grafik, berita | [Bloomberg Terminal alternative](../guides/bloomberg-terminal-alternative.md) |
| Aplikasi AI untuk analisis saham | 37 agen AI, chat, kunci LLM Anda sendiri atau model lokal lewat Ollama | [AI stock analysis](../guides/ai-stock-analysis-agents.md) |
| Trading algoritmik | Pembuat strategi tanpa kode, scanner, API broker | [Algo trading software](../guides/algorithmic-trading-software-broker-api.md) |
| Backtesting dan paper trading | Lima mesin, uji walk-forward, Monte Carlo, akun virtual | [Backtesting software](../guides/backtesting-paper-trading-software.md) |
| Opsi dan portofolio | Harga opsi, Greeks, permukaan volatilitas, VaR, optimasi portofolio | [Options pricing and DCF](../guides/options-pricing-dcf-portfolio-optimization.md) |
| Kripto | 14 bursa, order book, Polymarket dan Kalshi | [Crypto trading terminal](../guides/crypto-trading-terminal-prediction-markets.md) |
| Data pasar dan ekonomi | 204 konektor, 145 di antaranya tanpa API key | [Stock data](../guides/free-stock-market-data-api-python.md) · [Economic data](../guides/free-economic-data-api-fred-imf-world-bank.md) |
| Claude Code, Codex, Cursor | Server MCP bawaan di komputer Anda sendiri | [MCP server](../guides/mcp-server-stock-market-data.md) |

<sub>Semua panduan berbahasa Inggris.</sub>

## Untuk pasar saham Indonesia

- Kode saham Bursa Efek Indonesia (IDX) memakai akhiran `.JK`, misalnya `BBCA.JK`.
- Data ekonomi tersedia dari Bank Dunia, IMF, dan Asian Development Bank.
- Tidak ada koneksi ke broker Indonesia. Riset, backtesting, dan paper trading (simulasi dengan uang virtual) tetap bisa dipakai.
- Akun MetaTrader 4/5 dapat dihubungkan.

## Instal

| Sistem | Berkas |
|---|---|
| Windows 10 / 11 (x64) | `.exe` |
| macOS (Apple Silicon) | `.dmg` |
| Ubuntu 22.04+, Debian 12+ | `.deb` |
| Distribusi Linux lainnya | Flatpak |

Semua berkas ada di [halaman rilis](https://github.com/Fincept-Corporation/FinceptTerminal/releases/latest). Saat pertama kali dibuka, Anda membuat akun Fincept gratis dan masuk. Setelah itu aplikasi memasang Python miliknya sendiri. Pengembang yang ingin membangun dari kode sumber bisa membaca [GETTING_STARTED](../GETTING_STARTED.md).

## Open source atau Enterprise?

Repositori ini adalah edisi gratis berlisensi AGPL-3.0 untuk belajar, pemakaian pribadi, dan riset akademik, dengan satu rilis per bulan. [Fincept Terminal Enterprise](https://finceptterminal.ai/enterprise) adalah edisi privat untuk perusahaan dan profesional, dengan data sendiri, kredit AI, dan dukungan prioritas. Harga terbaru: [halaman harga](https://finceptterminal.ai/pricing).

## Pertanyaan umum

**Apakah Fincept Terminal gratis?** Ya. Anda hanya membayar data atau layanan AI yang Anda pilih sendiri untuk dihubungkan.

**Apakah ini Bloomberg Terminal asli?** Bukan. Ini proyek independen. Tidak ada data Bloomberg maupun chat Bloomberg, tetapi riset, analisis, dan trading tercakup.

**Apakah harus bisa coding?** Tidak. Jika Anda menguasai Python, Anda bisa menambahkan skrip sendiri.

**Bisakah dipakai sebagai software trading saham atau robot trading saham?** Ada pembuat strategi tanpa kode, scanner, API broker, backtesting, dan paper trading. Namun belum ada koneksi ke broker Indonesia.

## Asal data

**Fincept memiliki kode di repositori ini, bukan data pasar yang Anda lihat dengannya.** Terminal ini adalah perangkat lunak yang berjalan di komputer Anda. Fincept tidak memasok, menjual, atau menjual kembali data harga bursa melaluinya.

- **Harga berasal dari sumber Anda sendiri.** Kuotasi, grafik, order book, dan option chain, untuk NSE, BSE, atau bursa lain mana pun, diambil oleh terminal di mesin Anda, langsung dari sumber yang Anda pilih: akun broker Anda, feed publik bursa, atau penyedia seperti Yahoo Finance, dengan login atau API key Anda sendiri.
- **Aturan tiap sumber berlaku atas datanya.** Bursa dan broker biasanya hanya mengizinkan datanya dipakai untuk keperluan Anda sendiri. Menampilkannya kepada publik atau meneruskannya kepada orang lain biasanya memerlukan lisensi dari bursa (untuk NSE, dari NSE Data & Analytics). API broker seperti Kite Connect hanya untuk pemakaian pribadi.
- **Fitur akun Fincept**, yaitu sign-in, AI dengan kredit Fincept, dan, jika Anda mengaktifkannya, sinkronisasi watchlist dan portofolio Anda sendiri, menggunakan server Fincept.

## Lisensi

**AGPL-3.0-or-later**, teks lengkap di [LICENSE](../../LICENSE).

Gratis untuk pemakaian pribadi, belajar, dan riset akademik. AGPL-3.0 adalah **copyleft kuat, bukan permisif**: jika Anda mendistribusikan build yang dimodifikasi, atau menjalankannya sebagai layanan yang diakses orang lain, Anda wajib memublikasikan perubahan Anda di bawah lisensi yang sama. Bagi sebagian besar tim hukum, poin inilah yang mengakhiri diskusi. Karena itu perusahaan memilih **[Enterprise](https://finceptterminal.ai/enterprise)**, yang bersifat proprietary dan tidak membawa kewajiban copyleft yang harus dikelola. Pemakaian pribadi yang tidak didistribusikan tidak menimbulkan kewajiban apa pun.

Fincept tidak lagi menjual lisensi komersial atau akademik terpisah untuk repositori ini. Kebutuhan komersial, perusahaan, dan universitas dilayani oleh **[Fincept Terminal Enterprise](https://finceptterminal.ai/enterprise)**.

**Merek dagang.** "Fincept", "Fincept Terminal", dan logo Fincept adalah merek dagang Fincept Corporation. Penggunaan dalam produk fork, turunan, rebranding, atau komersial apa pun memerlukan izin tertulis terlebih dahulu.

<sub>Bloomberg dan Bloomberg Terminal adalah merek dagang Bloomberg Finance L.P. Fincept tidak berafiliasi dengan Bloomberg. Tidak ada bagian dari halaman ini yang merupakan saran investasi. · Versi asli bahasa Inggris: [README.md](../../README.md)</sub>
