#pragma once
// NewsLocalFeeds — outlets of one country, mostly in its own language: part of the built-in catalogue
// everywhere, switched on by default only for users of that country. Included by NewsService_Feeds.cpp.
//
// Each address answered on 2026-12-28 with items of that day (the central banks' with their latest release).

#include "services/news/NewsService.h"

namespace fincept::services {

struct NewsLocalFeed {
    const char* country;
    const char* id;
    const char* name;
    const char* url;
    const char* category;
    const char* region;
    int tier;
    const char* lang;
};

inline constexpr NewsLocalFeed kNewsLocalFeeds[] = {
    {"CA", "globe-business", "The Globe and Mail Business",
     "https://www.theglobeandmail.com/arc/outboundfeeds/rss/category/business/", "MARKETS", "CANADA", 2, "en"},
    {"CA", "financial-post", "Financial Post", "https://financialpost.com/feed", "MARKETS", "CANADA", 2, "en"},
    {"CA", "bnn-bloomberg", "BNN Bloomberg",
     "https://www.bnnbloomberg.ca/arc/outboundfeeds/rss/category/business/?outputType=xml", "MARKETS", "CANADA", 2,
     "en"},
    {"CA", "cbc-business", "CBC Business", "https://www.cbc.ca/webfeed/rss/rss-business", "ECONOMIC", "CANADA", 2,
     "en"},
    {"CA", "boc-press", "Bank of Canada", "https://www.bankofcanada.ca/feed/?post_type=press", "REGULATORY", "CANADA",
     1, "en"},
    {"ID", "cnbc-indonesia", "CNBC Indonesia Market", "https://www.cnbcindonesia.com/market/rss", "MARKETS", "SEA", 2,
     "id"},
    {"ID", "antara-ekonomi", "Antara Ekonomi", "https://www.antaranews.com/rss/ekonomi.xml", "ECONOMIC", "SEA", 2,
     "id"},
    {"ID", "detik-finance", "detikFinance", "https://finance.detik.com/rss", "MARKETS", "SEA", 2, "id"},
    {"ID", "cnn-indonesia-eko", "CNN Indonesia Ekonomi", "https://www.cnnindonesia.com/ekonomi/rss", "ECONOMIC", "SEA",
     2, "id"},
    {"ID", "antara-en-business", "Antara Business (English)", "https://en.antaranews.com/rss/business-investment.xml",
     "MARKETS", "SEA", 2, "en"},
    {"MY", "malaymail-money", "Malay Mail Money", "https://www.malaymail.com/feed/rss/money", "MARKETS", "SEA", 2,
     "en"},
    {"MY", "fmt-business", "FMT Business", "https://www.freemalaysiatoday.com/category/business/feed/", "MARKETS",
     "SEA", 2, "en"},
    {"VN", "vnexpress-kinhdoanh", "VnExpress Kinh doanh", "https://vnexpress.net/rss/kinh-doanh.rss", "ECONOMIC", "SEA",
     2, "vi"},
    {"VN", "cafef-ck", "CafeF Chứng khoán", "https://cafef.vn/thi-truong-chung-khoan.rss", "MARKETS", "SEA", 2, "vi"},
    {"VN", "vneconomy-ck", "VnEconomy Chứng khoán", "https://vneconomy.vn/chung-khoan.rss", "MARKETS", "SEA", 2, "vi"},
    {"SG", "business-times-sg", "The Business Times", "https://www.businesstimes.com.sg/rss/companies-markets",
     "MARKETS", "SEA", 2, "en"},
    {"TW", "cna-tw-finance", "中央社財經", "https://feeds.feedburner.com/rsscna/finance", "MARKETS", "ASIA", 2, "zh"},
    {"TW", "udn-money", "經濟日報", "https://money.udn.com/rssfeed/news/1001/5590?ch=money", "MARKETS", "ASIA", 2,
     "zh"},
    {"TW", "ltn-business", "自由財經", "https://news.ltn.com.tw/rss/business.xml", "ECONOMIC", "ASIA", 2, "zh"},
    {"TW", "focus-taiwan", "Focus Taiwan", "https://feeds.feedburner.com/rsscna/engnews", "GEOPOLITICS", "ASIA", 2,
     "en"},
    {"CN", "chinanews-finance", "中新网财经", "https://www.chinanews.com.cn/rss/finance.xml", "ECONOMIC", "CHINA", 2,
     "zh"},
    {"CN", "cgtn-business", "CGTN Business", "https://www.cgtn.com/subscribe/rss/section/business.xml", "ECONOMIC",
     "CHINA", 2, "en"},
    {"HK", "rthk-finance-zh", "香港電台財經", "https://rthk.hk/rthk/news/rss/c_expressnews_cfinance.xml", "MARKETS",
     "CHINA", 2, "zh"},
    {"HK", "rthk-finance", "RTHK Finance", "https://rthk.hk/rthk/news/rss/e_expressnews_efinance.xml", "MARKETS",
     "CHINA", 2, "en"},
    {"HK", "newsgovhk-finance", "news.gov.hk Finance",
     "https://www.news.gov.hk/en/categories/finance/html/articlelist.rss.xml", "ECONOMIC", "CHINA", 1, "en"},
    {"KR", "hankyung-finance", "한국경제 증권", "https://www.hankyung.com/feed/finance", "MARKETS", "KOREA", 2, "ko"},
    {"KR", "mk-stock", "매일경제 증권", "https://www.mk.co.kr/rss/50200011/", "MARKETS", "KOREA", 2, "ko"},
    {"KR", "yna-economy", "연합뉴스 경제", "https://www.yna.co.kr/rss/economy.xml", "ECONOMIC", "KOREA", 2, "ko"},
    {"TR", "bloomberg-ht", "Bloomberg HT", "https://www.bloomberght.com/rss", "MARKETS", "MENA", 2, "tr"},
    {"TR", "aa-ekonomi", "Anadolu Ajansı Ekonomi", "https://www.aa.com.tr/tr/rss/default?cat=ekonomi", "ECONOMIC",
     "MENA", 2, "tr"},
    {"BR", "valor", "Valor Econômico", "https://pox.globo.com/rss/valor/", "MARKETS", "LATAM", 2, "pt"},
    {"BR", "exame", "Exame", "https://exame.com/feed/", "MARKETS", "LATAM", 2, "pt"},
    {"BR", "agencia-brasil-eco", "Agência Brasil Economia", "https://agenciabrasil.ebc.com.br/rss/economia/feed.xml",
     "ECONOMIC", "LATAM", 2, "pt"},
    {"RU", "vedomosti-finance", "Ведомости Финансы", "https://www.vedomosti.ru/rss/rubric/finance", "MARKETS", "CIS", 2,
     "ru"},
    {"RU", "interfax-ru", "Интерфакс", "https://www.interfax.ru/rss.asp", "ECONOMIC", "CIS", 2, "ru"},
    {"RU", "cbr-press", "Банк России", "https://www.cbr.ru/rss/RssPress", "REGULATORY", "CIS", 1, "ru"},
    {"FR", "bfm-business", "BFM Business", "https://www.bfmtv.com/rss/economie/", "ECONOMIC", "EU", 2, "fr"},
};

/// Feeds of the general catalogue that are off elsewhere and on in their own country.
inline constexpr struct {
    const char* country;
    const char* id;
} kNewsOnAtHome[] = {{"BR", "infomoney"},      {"BR", "estadao-economia"}, {"BR", "bbc-brasil"},  {"RU", "rbc-ru"},
                     {"RU", "kommersant-eco"}, {"AU", "smh-business"},     {"GB", "boe-speeches"}};

/// The catalogue as it is for a user in `country` (ISO alpha-2).
inline void add_local_feeds(QVector<RSSFeed>& feeds, const QString& country) {
    for (RSSFeed& f : feeds) {
        for (const auto& at : kNewsOnAtHome) {
            if (f.id == QLatin1String(at.id) && country == QLatin1String(at.country))
                f.default_enabled = true;
        }
    }
    for (const NewsLocalFeed& l : kNewsLocalFeeds) {
        RSSFeed f;
        f.id = QString::fromLatin1(l.id);
        f.name = QString::fromUtf8(l.name);
        f.url = QString::fromLatin1(l.url);
        f.category = QString::fromLatin1(l.category);
        f.region = QString::fromLatin1(l.region);
        f.source = f.name.toUpper();
        f.tier = l.tier;
        f.lang = QString::fromLatin1(l.lang);
        f.default_enabled = country == QLatin1String(l.country);
        feeds.append(f);
    }
}

} // namespace fincept::services
