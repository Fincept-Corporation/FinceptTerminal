// src/screens/docs/DocsScreen_Pages_Intro.cpp
//
// Intro and orientation pages: Welcome, What's New, Getting Started, Keyboard
// Shortcuts, Dashboard, Markets, News, Watchlist, Screener.
//
// Every tab, button and number named here is one the screen really has.
//
// Part of the partial-class split of DocsScreen.cpp.

#include "core/keys/KeyConfigManager.h"
#include "screens/docs/DocsScreen.h"
#include "screens/docs/DocsScreen_internal.h"
#include "ui/theme/Theme.h"

#include <QCoreApplication>
#include <QFrame>
#include <QHBoxLayout>
#include <QKeySequence>
#include <QLabel>
#include <QList>
#include <QMap>
#include <QScrollArea>
#include <QVBoxLayout>
#include <QWidget>

namespace fincept::screens {

using fincept::screens::docs_internal::SCROLL_SS;

// ============================================================================
// Page builders — Welcome & Getting Started
// ============================================================================

QWidget* DocsScreen::page_welcome() {
    auto* scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setStyleSheet(SCROLL_SS());

    auto* page = new QWidget(this);
    page->setStyleSheet(QString("background: %1;").arg(ui::colors::BG_BASE()));
    auto* vl = new QVBoxLayout(page);
    vl->setContentsMargins(20, 16, 20, 20);
    vl->setSpacing(12);

    vl->addWidget(make_heading(tr("FINCEPT TERMINAL  —  DOCUMENTATION")));
    // Version comes from the running application — the hardcoded "v4.0.0" was
    // already stale against the shipped 4.0.1.
    vl->addWidget(make_muted_label(
        tr("v%1  |  Native C++ Financial Intelligence Terminal").arg(QCoreApplication::applicationVersion())));

    auto* sep = new QFrame;
    sep->setFrameShape(QFrame::HLine);
    sep->setStyleSheet(QString("color: %1;").arg(ui::colors::BORDER_DIM()));
    vl->addWidget(sep);

    vl->addWidget(
        make_section_panel("■", tr("WHAT IS FINCEPT TERMINAL?"),
                           tr("Fincept Terminal is a desktop program for markets, research and trading, written in "
                              "native C++ with Qt6. Market data, broker and exchange accounts, analytics, AI and "
                              "reports share one workspace of more than 50 screens.\n\n"
                              "The data comes from your own brokers, public sources and the providers you add. Most of "
                              "the analytics run on your computer."),
                           ui::colors::AMBER));

    vl->addWidget(
        make_section_panel("■", tr("KEY CAPABILITIES"),
                           tr("■  Market data, news and research for your own country as well as the large markets\n"
                              "■  Stock and derivatives trading through 23 brokers, crypto trading on 14 exchanges\n"
                              "■  Paper trading without any account, for shares, funds, currencies and crypto\n"
                              "■  Strategies: build, backtest with five engines, run on paper, then live\n"
                              "■  Trade Journal: every execution of your accounts and what your trades earned\n"
                              "■  Portfolio, options, bond and company valuation tools\n"
                              "■  AI Quant Lab, and the QuantLib suite with 18 modules\n"
                              "■  AI Chat and agents on the AI model you choose, also one on your own computer\n"
                              "■  Claude Code, Codex and other agents can work in the terminal for you\n"
                              "■  More than 200 data connectors, reports, notebooks, a spreadsheet and workflows"),
                           ui::colors::POSITIVE));

    vl->addWidget(make_section_panel("■", tr("WHO IS THIS FOR?"),
                                     tr("■  Retail traders seeking institutional-quality tools\n"
                                        "■  Quantitative researchers and data scientists\n"
                                        "■  Portfolio managers and financial analysts\n"
                                        "■  Finance students learning markets and analytics\n"
                                        "■  Algorithmic trading developers\n"
                                        "■  Crypto traders needing multi-exchange access\n"
                                        "■  Economics researchers working with global datasets"),
                                     ui::colors::INFO));

    vl->addWidget(make_section_panel("■", tr("USING THIS GUIDE"),
                                     tr("The list on the left has one page for each screen. The search box above it "
                                        "(Ctrl+F) looks in titles and in the text of every page, and OPEN SCREEN "
                                        "opens the screen a page is about. What's New lists the changes of this "
                                        "version."),
                                     ui::colors::TEXT_SECONDARY));

    vl->addStretch();
    scroll->setWidget(page);
    return scroll;
}

QWidget* DocsScreen::page_whats_new() {
    // The changes since the release before this one. Rewrite it with every version bump
    // (CMakeLists.txt) together with the <release> notes under packaging/.
    return make_page(
        tr("WHAT'S NEW"), tr("Changes in version %1").arg(QStringLiteral("4.5.4")),
        {
            {tr("YOUR COUNTRY"),
             tr("■  Choose your country in Settings › General. Exchange, currency, news, market hours and example "
                "symbols follow it on every screen\n"
                "■  Prices, company figures, announcements and official statistics for many more countries, among them "
                "China, Indonesia, Brazil, Turkey, South Korea, Vietnam, Taiwan and Malaysia\n"
                "■  Korean, Russian and Malay are new: the terminal now has 14 languages besides English")},
            {tr("YOUR AI MODEL"),
             tr("■  More than 30 AI providers in Settings › LLM Config, and any other OpenAI-compatible server by its "
                "address\n"
                "■  A provider you set active is now used by AI Chat and the agents everywhere")},
            {tr("TRADING AND STRATEGIES"),
             tr("■  Trade Journal — every execution of your accounts, the trades made of them, and what they earned "
                "after charges\n"
                "■  Algo strategies run on paper with public prices, without a broker, and can trade in your paper "
                "account\n"
                "■  PAPER TRADE in Backtesting starts the strategy you just tested")},
            {tr("DEEPER ANALYSIS"),
             tr("■  Backtests say whether a result could be luck\n"
                "■  New views: INSIGHTS in Watchlist, TREND in Markets, MAP in the Screener, DECISIONS in Portfolio, "
                "AGAINST HOLDING in Alpha Arena\n"
                "■  IN CONTEXT and TOGETHER explain economic series\n"
                "■  Company filings show what changed in a year\n"
                "■  Many figures in portfolio, risk, technical and backtest results were checked and corrected")},
            {tr("SAFETY AND SETUP"),
             tr("■  Daily backups of your data with restore, in Settings › Storage & Cache\n"
                "■  Substitute price sources and a proxy, in Settings › Data Sources\n"
                "■  Help › Save Diagnostics collects the logs for a support ticket in one file\n"
                "■  On Linux the terminal comes as a Flatpak or a .deb package; the AppImage and the .rpm have ended")},
        });
}

QWidget* DocsScreen::page_getting_started() {
    auto* scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setStyleSheet(SCROLL_SS());

    auto* page = new QWidget(this);
    page->setStyleSheet(QString("background: %1;").arg(ui::colors::BG_BASE()));
    auto* vl = new QVBoxLayout(page);
    vl->setContentsMargins(20, 16, 20, 20);
    vl->setSpacing(12);

    vl->addWidget(make_heading(tr("GETTING STARTED")));
    vl->addWidget(make_muted_label(tr("Your first steps with Fincept Terminal")));

    auto* sep = new QFrame;
    sep->setFrameShape(QFrame::HLine);
    sep->setStyleSheet(QString("color: %1;").arg(ui::colors::BORDER_DIM()));
    vl->addWidget(sep);

    vl->addWidget(
        make_section_panel("1", tr("LAUNCH & LOGIN"),
                           tr("When you first launch Fincept Terminal, you'll see the login screen. "
                              "You can:\n\n"
                              "■  Register a new account with your email (confirm it with the verification "
                              "code we email you)\n"
                              "■  Continue with Google\n"
                              "■  Log in with existing credentials (plus your two-factor code, if enabled)\n\n"
                              "After login you set a 6-digit PIN that unlocks the terminal — it also locks "
                              "after a period of inactivity, or on demand with Ctrl+L. You land on the "
                              "Dashboard — your home base. Free accounts see Plans & Pricing once per "
                              "release; CONTINUE WITH FREE goes straight in."),
                           ui::colors::POSITIVE));

    vl->addWidget(
        make_section_panel("2", tr("THE INTERFACE"),
                           tr("The terminal is a dockable workspace:\n\n"
                              "TOOLBAR (top) — File, Navigate, View and Help menus, credits and plan\n"
                              "TABS (below it) — the main screens, from DASHBOARD to PROFILE; the other "
                              "screens are in the Navigate menu\n"
                              "PANELS — every screen opens as a panel you can tab, split, float, or tear "
                              "off into its own window (right-click a panel tab)\n"
                              "SEARCH (Ctrl+K, or click the box in the header) — type a symbol, a screen or what "
                              "you want to do and press Enter; no prefix is needed\n"
                              "STATUS BAR (bottom) — version, state of the data, running analytics, the "
                              "linked symbol and notifications\n\n"
                              "Click the coloured dot in a panel header to link panels, so they share their "
                              "selected symbol. F9 opens Chat Mode, the terminal as a conversation."),
                           ui::colors::INFO));

    vl->addWidget(make_section_panel("3", tr("YOUR COUNTRY AND LANGUAGE"),
                                     tr("The first start asks for your country and sets exchange, currency, news and "
                                        "market hours for you. Change it at any time in Settings › General, where "
                                        "you also choose the language.\n\n"
                                        "Nothing needs a paid key to begin: markets, news, research and paper trading "
                                        "work with public sources. Keys for other providers go in Settings › "
                                        "Credentials."),
                                     ui::colors::CYAN));

    vl->addWidget(make_section_panel("4", tr("KEYBOARD SHORTCUTS"),
                                     tr("F11  — Toggle fullscreen\n"
                                        "F10  — Focus mode (hide toolbar/status bars for maximum screen space)\n"
                                        "F5   — Refresh current screen\n"
                                        "Ctrl+P — Save a screenshot\n\n"
                                        "See the Keyboard Shortcuts topic for the full list. Every binding can be "
                                        "changed in Settings → Keybindings."),
                                     ui::colors::AMBER));

    vl->addWidget(make_section_panel("5", tr("SUBSCRIPTION PLANS"),
                                     tr("Your Fincept account has two plans. Credits pay for cloud analytics, AI "
                                        "and premium data calls:\n\n"
                                        "■  FREE — signup credits and community support; start right away\n"
                                        "■  PRO — $10/month: a monthly credit allowance, higher limits, every cloud "
                                        "analytics module and priority support\n\n"
                                        "Open Plans & Pricing from the plan badge in the toolbar, Profile → Billing "
                                        "or the command palette (Ctrl+Shift+P → \"plans\"). Your balance and "
                                        "payment history are under Profile → Billing.\n\n"
                                        "Firms and teams: Fincept Terminal Enterprise is the private edition — a "
                                        "separate product with its own accounts (finceptterminal.ai/enterprise)."),
                                     ui::colors::AMBER));

    vl->addWidget(
        make_skill_panel(tr("Explore the Dashboard, set up a watchlist, browse market data"),
                         tr("Configure broker connections, set up paper trading, explore analytics"),
                         tr("Deploy algo strategies, use QuantLib suite, build custom workflows"),
                         tr("Connect your own agents and MCP servers, write notebooks, combine several accounts")));

    vl->addStretch();
    scroll->setWidget(page);
    return scroll;
}

QWidget* DocsScreen::page_keyboard_shortcuts() {
    // Built from the live KeyConfigManager rather than a hand-written list: the
    // old static page named four shortcuts and menus that no longer exist, and
    // could not know about rebinds. Numbered runs (Focus Window 1-9, Move to
    // Monitor 1-9) are collapsed into one row each.
    auto& km = KeyConfigManager::instance();
    auto key_text = [&km](KeyAction a) {
        const QString k = km.key(a).toString(QKeySequence::NativeText);
        return k.isEmpty() ? QStringLiteral("—") : k;
    };

    struct Row {
        QString keys;
        QString what;
    };
    QMap<QString, QList<Row>> groups;
    QStringList group_order;
    auto add_row = [&](const QString& group, const QString& keys, const QString& what) {
        if (!groups.contains(group))
            group_order.append(group);
        groups[group].append({keys, what});
    };

    for (const KeyAction a : km.all_actions()) {
        switch (a) {
            case KeyAction::FocusWindow1:
                add_row(km.group_name(a), QString("%1 … %2").arg(key_text(a), key_text(KeyAction::FocusWindow9)),
                        tr("Focus window 1–9"));
                break;
            case KeyAction::MoveWindowToMonitor1:
                add_row(km.group_name(a),
                        QString("%1 … %2").arg(key_text(a), key_text(KeyAction::MoveWindowToMonitor9)),
                        tr("Move window to monitor 1–9"));
                break;
            case KeyAction::FocusWindow2:
            case KeyAction::FocusWindow3:
            case KeyAction::FocusWindow4:
            case KeyAction::FocusWindow5:
            case KeyAction::FocusWindow6:
            case KeyAction::FocusWindow7:
            case KeyAction::FocusWindow8:
            case KeyAction::FocusWindow9:
            case KeyAction::MoveWindowToMonitor2:
            case KeyAction::MoveWindowToMonitor3:
            case KeyAction::MoveWindowToMonitor4:
            case KeyAction::MoveWindowToMonitor5:
            case KeyAction::MoveWindowToMonitor6:
            case KeyAction::MoveWindowToMonitor7:
            case KeyAction::MoveWindowToMonitor8:
            case KeyAction::MoveWindowToMonitor9:
                break; // folded into the 1–9 rows above
            default:
                add_row(km.group_name(a), key_text(a), km.display_name(a));
                break;
        }
    }

    // No capture: tr() is a static member, and an unused `this` capture is a
    // -Wunused-lambda-capture error on Apple Clang.
    auto group_title = [](const QString& g) {
        if (g == QLatin1String("Global"))
            return tr("GLOBAL SHORTCUTS");
        if (g == QLatin1String("Navigation"))
            return tr("COMMAND BAR NAVIGATION");
        if (g == QLatin1String("News"))
            return tr("NEWS SCREEN");
        if (g == QLatin1String("Code Editor"))
            return tr("CODE EDITOR");
        if (g == QLatin1String("Windows"))
            return tr("WINDOWS & PANELS");
        return g.toUpper();
    };

    std::vector<std::pair<QString, QString>> sections;
    for (const QString& g : group_order) {
        QStringList lines;
        for (const Row& r : groups.value(g))
            lines << QString("%1  —  %2").arg(r.keys, r.what);
        sections.emplace_back(group_title(g), lines.join('\n'));
    }

    sections.emplace_back(
        tr("COMMAND BAR"),
        tr("Ctrl+\\  —  Toggle the command bar. Type a function code or a verb to do almost anything in the "
           "terminal; type \"?\" to list the actions available."));
    sections.emplace_back(
        tr("MENUS"),
        tr("FILE — New Window, Move to Monitor, Close Window / Close All Windows, New / Open / Save / Save As "
           "layout, Import / Export layout, File Manager, Refresh Panel\n"
           "NAVIGATE — Markets & Data, Trading & Portfolio, Crypto, Research & Intelligence and Tools sub-menus, "
           "plus Docs, Support and About\n"
           "VIEW — Search, Component Browser, Fullscreen, Focus Mode, Always on Top, Quick Switch (workspace "
           "perspectives), Refresh Screen, Take Screenshot\n"
           "HELP — Help Center, Documentation, Report a Problem, Save Diagnostics, Check for Updates, About, Terms "
           "of Service, Privacy Policy, Trademarks, Plans & Pricing, Logout"));
    sections.emplace_back(tr("CUSTOMIZING"),
                          tr("Every binding above can be changed in Settings → Keybindings. This page shows the "
                             "bindings currently in effect."));

    return make_page(tr("KEYBOARD SHORTCUTS"), tr("Global shortcuts and navigation keys"), sections);
}

// ============================================================================
// Core Screens
// ============================================================================

QWidget* DocsScreen::page_dashboard() {
    return make_page(
        tr("DASHBOARD"), tr("Your home base — customizable widget grid with live market data"),
        {
            {tr("OVERVIEW"), tr("The Dashboard is a grid of tiles you arrange yourself, with a ticker bar above it and "
                                "a market pulse panel beside it: risk-on or risk-off, how broad the move is, the top "
                                "gainers and losers, and which markets are open.")},
            {tr("ARRANGING IT"),
             tr("■  Add tiles from a list of more than 50, drag them, resize them, and give each its own settings\n"
                "■  The region list in the toolbar sets indices, currencies, sectors and example symbols of every "
                "tile\n"
                "■  RESET offers ready-made templates, among them India Markets, Asia-Pacific and Europe\n"
                "■  LAYOUTS saves, switches, exports and imports your arrangements\n"
                "■  Tiles for one symbol can join a colour link group and follow the linked panels")},
            {tr("AVAILABLE WIDGETS"),
             tr("■  Markets — Market Indices, FX Rates, Crypto Markets, Commodities, Sector Map, Top Movers, "
                "Risk-On / Risk-Off, Yield Curve\n"
                "■  One symbol — Stock Quote, Quote Strip, Candle Chart, Options Snapshot\n"
                "■  News and dates — News Feed, Economic Calendar, Earnings Calendar\n"
                "■  Your money — Portfolio Summary, Portfolio Performance, Portfolio Risk, Open Positions, Today P&L\n"
                "■  Tools — Watchlist, Stock Screener, and Quick Trade, which prepares an order for Equity Trading "
                "but places nothing itself")},
            {tr("REAL-WORLD USAGE"),
             tr("■  Morning routine: Check top movers, review overnight news, scan economic calendar\n"
                "■  Active trading: Pin stock quote + quick trade widgets, monitor watchlist\n"
                "■  Portfolio management: Use portfolio summary + risk metrics + performance\n"
                "■  Sector rotation: Combine sector heatmap + top movers + indices")},
        });
}

QWidget* DocsScreen::page_markets() {
    return make_page(
        tr("MARKETS"), tr("Your market, the large markets and all asset classes at a glance"),
        {
            {tr("OVERVIEW"), tr("Markets shows prices in panels: stock indices, forex, commodities, bonds, ETFs and "
                                "cryptocurrencies, and shares of your own market next to those of the United States "
                                "and a neighbour. The panels follow the country you chose.")},
            {tr("VIEWS"), tr("■  PANELS (Alt+1) — the price tables\n"
                             "■  HEATMAP (Alt+2) — the same symbols by size and change\n"
                             "■  MOVERS (Alt+3) — the largest gains and losses\n"
                             "■  TREND (Alt+4) — how many symbols are above their 50- and 200-day average, and what "
                             "stands out")},
            {tr("KEY FEATURES"),
             tr("■  DETAIL (Ctrl+D) — chart and key figures of the selected symbol, with RESEARCH, TRADE, NEWS and + "
                "WATCHLIST. Double-click opens Equity Research\n"
                "■  LAYOUT › Add panel — your own panel, by ticker, name or ISIN\n"
                "■  Refresh live, every minute (default) up to every hour, or off\n"
                "■  Export all panels as CSV")},
            {tr("REAL-WORLD USAGE"), tr("■  Pre-market: Scan global indices to gauge overnight sentiment\n"
                                        "■  Cross-market analysis: Compare US vs Europe vs Asia performance\n"
                                        "■  Commodity tracking: Monitor gold, oil, natural gas alongside equities\n"
                                        "■  FX correlation: Watch currency pairs relative to equity moves")},
        });
}

QWidget* DocsScreen::page_news() {
    return make_page(
        tr("NEWS"), tr("Headlines from many sources, grouped, searchable and watched for you"),
        {
            {tr("OVERVIEW"), tr("News collects headlines from many feeds and groups those about the same story. Each "
                                "shows its source, tone and the symbols it is about. OPEN shows the article on the "
                                "publisher's page.")},
            {tr("FILTERS"), tr("■  Categories — markets, earnings, economy, regulation, technology, energy, crypto, "
                               "geopolitics and defence\n"
                               "■  Time — from 1 hour to 30 days; sort by relevance or newest first\n"
                               "■  Region and language\n"
                               "■  MY HOLDINGS and MY WATCHLISTS — only news about your own companies\n"
                               "■  WIRE lists single headlines, CLST groups them by story")},
            {tr("KEY FEATURES"),
             tr("■  SAVED — saved searches that alert you on a ticker, a keyword, the tone or an unusual number of "
                "reports, with quiet hours\n"
                "■  CHARTS — tone and coverage over time; REACTION shows what the price did after each headline\n"
                "■  ANALYZE — an AI reading of the article; uses credits\n"
                "■  TRANSLATE — the headline and summary in your language")},
            {tr("REAL-WORLD USAGE"), tr("■  Event-driven trading: Monitor breaking news for tradable events\n"
                                        "■  Sentiment tracking: Gauge market mood before making positions\n"
                                        "■  Due diligence: Research a company before investing\n"
                                        "■  Macro awareness: Track central bank news, policy changes")},
        });
}

QWidget* DocsScreen::page_watchlist() {
    return make_page(
        tr("WATCHLIST"), tr("Your symbols with live quotes, alerts and analysis"),
        {
            {tr("OVERVIEW"), tr("Keep as many lists as you like, with groups, notes and one display currency for all "
                                "symbols. Lists are saved between sessions.")},
            {tr("VIEWS"), tr("■  TABLE — prices and key figures\n"
                             "■  MAP — the list by size and change\n"
                             "■  CORRELATION — which symbols move together\n"
                             "■  INSIGHTS — who leads, which moves are unusual, and how diversified the list is\n"
                             "■  DETAIL — chart and figures of the selected symbol. Double-click opens Equity "
                             "Research")},
            {tr("KEY FEATURES"), tr("■  ALERTS — price, change of the day, unusual volume, a new 52-week high or low, "
                                    "and crossing a moving average\n"
                                    "■  LIST — import CSV or JSON, export, duplicate, merge, or test the whole list in "
                                    "Backtesting\n"
                                    "■  Right-click a symbol for research, trading, news and more")},
            {tr("REAL-WORLD USAGE"),
             tr("■  Organize by strategy: separate watchlists for day trades, swing trades, long-term\n"
                "■  Sector watchlists: group symbols by industry for sector rotation\n"
                "■  Earnings watchlist: track companies reporting this week\n"
                "■  Correlation pairs: group correlated instruments together")},
        });
}

QWidget* DocsScreen::page_screener() {
    return make_page(
        tr("SCREENER"), tr("Equity screener — predefined screens and a custom criteria builder"),
        {
            {tr("OVERVIEW"), tr("The Screener runs Yahoo Finance equity screens. Pick one of the predefined screens "
                                "or build your own criteria, then sort, export or act on the results.")},
            {tr("PREDEFINED SCREENS"), tr("■  22 ready-made screens: day gainers / losers, most actives, 52-week "
                                          "gainers, high dividend yield, regional movers and more\n"
                                          "■  Large caps of your region with live quotes")},
            {tr("CUSTOM CRITERIA"), tr("■  Build a screen from 76 fields (valuation, profitability, growth, size, "
                                       "price action, …) and 8 technical ones: price against its 20-, 50- and "
                                       "200-day average, the 50-day against the 200-day average, RSI, distance "
                                       "from the 52-week high and low, volume against its average\n"
                                       "■  Region (50 countries), exchange, sector, industry and peer-group pickers\n"
                                       "■  Save a screen and run it again later")},
            {tr("WATCHING A SAVED SCREEN"),
             tr("■  \"Tell me what is new\" above a saved screen runs it by itself: daily after the close of its "
                "market or every few hours, while the terminal is open\n"
                "■  Each run remembers its matches and tells what is new and what dropped out, in the screener "
                "and as a notification (switch \"Price Alerts\" in Settings › Notifications)")},
            {tr("WORKING WITH RESULTS"),
             tr("■  Sortable results table, or MAP: the results on two metrics, and which are "
                "strongest on all criteria\n"
                "■  CSV export, or Add to report\n"
                "■  Add symbols to a watchlist\n"
                "■  Open in… Equity Research, Equity Trading, News and other screens")},
        });
}

// ============================================================================
// Trading
// ============================================================================

} // namespace fincept::screens
