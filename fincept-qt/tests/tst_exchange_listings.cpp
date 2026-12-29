// Unit tests for src/services/markets/ExchangeListingBook: an exchange's own list as
// scripts/exchange_listings.py delivers it, what trading takes from it, and the search in it.

#include "services/markets/ExchangeListingBook.h"

#include <QTest>

using namespace fincept::services;
using Match = ListingHit::Match;

namespace {

QByteArray tel_answer(const char* venue, const char* rows) {
    return QByteArray(R"({"ok":true,"venue":")") + venue +
           R"(","as_of":"2026-12-28","fetched_at":"2026-12-28T13:38:59Z","source":"The exchange","source_url":"https://e.x",)"
           R"("columns":["symbol","code","name","name_local","kind","lot","step","isin","currency","sector","stamp","short"],)"
           R"("rows":[)" +
           rows + R"(],"count":1,"notes":["No bonds."]})";
}

ExchangeListingBookPtr tel_book(const char* venue, const char* rows) {
    return ExchangeListingBook::read(tel_answer(venue, rows));
}

ExchangeListingBookPtr tel_hong_kong() {
    return tel_book("HKEX", R"(
        ["0001.HK","1","CKH HOLDINGS","長和","share",500,null,"KYG217651051","HKD","",1,1],
        ["0070.HK","70","RICH GOLDMAN","御德國際控股","share",20000,null,"","HKD","",1,0],
        ["0700.HK","700","TENCENT","騰訊控股","share",100,null,"KYG875721634","HKD","",1,1],
        ["2800.HK","2800","TRACKER FUND","盈富基金","fund",500,0.02,"HK2800008867","HKD","",0,1],
        ["7709.HK","7709","XL2CSOPTENCENT","南方兩倍做多騰訊","fund",100,null,"","HKD","",0,0])");
}

ExchangeListingBookPtr tel_shanghai() {
    return tel_book("SSE", R"(
        ["600519.SS","600519","KWEICHOW MOUTAI","贵州茅台","share",null,null,"","CNY","",null,null],
        ["601318.SS","601318","PING AN INSURANCE","中国平安","share",null,null,"","CNY","",null,null])");
}

ExchangeListingBookPtr tel_istanbul() {
    return tel_book("ISTANBUL", R"(
        ["GARAN.IS","GARAN","T. GARANTİ BANKASI A.Ş.","","share",null,null,"","","",null,null],
        ["ISCTR.IS","ISCTR","T. İŞ BANKASI A.Ş.","","share",null,null,"","","",null,null],
        ["THYAO.IS","THYAO","TÜRK HAVA YOLLARI A.O.","","share",null,null,"","","",null,null],
        ["YKBNK.IS","YKBNK","YAPI VE KREDİ BANKASI A.Ş.","","share",null,null,"","","",null,null])");
}

QStringList tel_symbols(const QVector<ListingHit>& hits) {
    QStringList out;
    for (const ListingHit& h : hits)
        out.append(h.listing.symbol);
    return out;
}

} // namespace

class TstExchangeListings : public QObject {
    Q_OBJECT

  private slots:
    void reads_a_list();
    void refuses_what_is_no_list();
    void tells_trading_what_the_list_states();
    void folds_names_data();
    void folds_names();
    void finds_codes();
    void finds_names();
    void best_first();
};

void TstExchangeListings::reads_a_list() {
    const ExchangeListingBookPtr book = tel_hong_kong();
    QVERIFY(book);
    QCOMPARE(book->venue, QStringLiteral("HKEX"));
    QCOMPARE(book->as_of, QDate(2026, 12, 28));
    QCOMPARE(book->fetched_at.toSecsSinceEpoch(), qint64(1798465139));
    QCOMPARE(book->notes, QStringList{QStringLiteral("No bonds.")});
    QCOMPARE(book->rows().size(), qsizetype(5));

    const ExchangeListing* l = book->find(QStringLiteral(" 0700.hk"));
    QVERIFY(l);
    QCOMPARE(l->code, QStringLiteral("700"));
    QCOMPARE(l->name_local, QStringLiteral("騰訊控股"));
    QCOMPARE(l->lot, 100.0);
    QCOMPARE(l->step, 0.0);
    QCOMPARE(l->stamp, std::optional<bool>(true));
    QCOMPARE(l->short_sale, std::optional<bool>(true));
    QVERIFY(!book->find(QStringLiteral("700")));
}

void TstExchangeListings::refuses_what_is_no_list() {
    QString why;
    QVERIFY(!ExchangeListingBook::read(R"({"ok":false,"status":"not_available","message":"No list for programs."})", &why));
    QCOMPARE(why, QStringLiteral("No list for programs."));
    QVERIFY(!ExchangeListingBook::read("", &why));
    QVERIFY(why.isEmpty());
    QVERIFY(!ExchangeListingBook::read(tel_answer("HKEX", "")));
    // Columns in another order, one of them missing, a row without a symbol.
    const ExchangeListingBookPtr book =
        ExchangeListingBook::read(R"({"ok":true,"venue":"XETRA","columns":["kind","symbol"],"rows":[["share","SAP.DE"],["share",""]]})");
    QVERIFY(book);
    QCOMPARE(book->rows().size(), qsizetype(1));
    QCOMPARE(book->rows().first().kind, QStringLiteral("share"));
    QVERIFY(book->rows().first().name.isEmpty());
    QVERIFY(!book->rows().first().stamp);
}

void TstExchangeListings::tells_trading_what_the_list_states() {
    using Kind = fincept::core::market::Listing::Kind;
    const ExchangeListingBookPtr hong_kong = tel_hong_kong();
    const auto share = hong_kong->find(QStringLiteral("0700.HK"))->rules();
    QCOMPARE(share.symbol, QStringLiteral("0700.HK"));
    QCOMPARE(share.lot, 100.0);
    QCOMPARE(share.kind, Kind::Share);
    QCOMPARE(share.taxed, std::optional<bool>(true));
    QCOMPARE(fincept::core::market::board_lot(share)->step, 100.0);
    const auto fund = hong_kong->find(QStringLiteral("2800.HK"))->rules();
    QCOMPARE(fund.kind, Kind::Fund);
    QCOMPARE(fund.price_step, 0.02);
    QCOMPARE(fund.taxed, std::optional<bool>(false));
    const ExchangeListingBookPtr shanghai = tel_shanghai();
    const auto unstated = shanghai->find(QStringLiteral("600519.SS"))->rules();
    QCOMPARE(unstated.lot, 0.0);
    QVERIFY(!unstated.taxed);
}

void TstExchangeListings::folds_names_data() {
    QTest::addColumn<QString>("name");
    QTest::addColumn<QString>("folded");
    QTest::newRow("Turkish") << QStringLiteral("TÜRKİYE ŞİŞE VE CAM ığ") << QStringLiteral("turkiye sise ve cam ig");
    QTest::newRow("Vietnamese") << QStringLiteral("Ngân hàng TMCP Đầu tư") << QStringLiteral("ngan hang tmcp dau tu");
    QTest::newRow("Portuguese") << QStringLiteral("Itaú Unibanco – Ações") << QStringLiteral("itau unibanco acoes");
    QTest::newRow("Polish, Danish") << QStringLiteral("Łódź Ørsted") << QStringLiteral("lodz orsted");
    QTest::newRow("traditional") << QStringLiteral("騰訊控股") << QStringLiteral("腾讯控股");
    QTest::newRow("simplified") << QStringLiteral("贵州茅台") << QStringLiteral("贵州茅台");
    QTest::newRow("full width") << QStringLiteral("ＴＣＬ　科技") << QStringLiteral("tcl 科技");
    QTest::newRow("Russian") << QStringLiteral("СБЕРБАНК") << QStringLiteral("сбербанк");
}

void TstExchangeListings::folds_names() {
    QFETCH(QString, name);
    QFETCH(QString, folded);
    QCOMPARE(fold_listing_name(name), folded);
}

void TstExchangeListings::finds_codes() {
    const QVector<ExchangeListingBookPtr> books{tel_hong_kong(), tel_shanghai()};
    for (const char* text : {"700", "0700", "00700", "0700.HK", "700.hk", "７００", "KYG875721634"}) {
        const QVector<ListingHit> hits = search_listings(books, QString::fromUtf8(text), 10);
        QVERIFY2(!hits.isEmpty(), text);
        QCOMPARE(hits.first().listing.symbol, QStringLiteral("0700.HK"));
        QCOMPARE(hits.first().match, Match::Code);
    }
    // The whole code before the ones that begin with it; no leading zeros added.
    QCOMPARE(tel_symbols(search_listings(books, QStringLiteral("70"), 10)),
             (QStringList{QStringLiteral("0070.HK"), QStringLiteral("0700.HK")}));
    QCOMPARE(tel_symbols(search_listings(books, QStringLiteral("600519"), 10)), QStringList{QStringLiteral("600519.SS")});
    QVERIFY(search_listings(books, QStringLiteral("700.SS"), 10).isEmpty());
    QVERIFY(search_listings(books, QStringLiteral("  "), 10).isEmpty());
    QVERIFY(search_listings({}, QStringLiteral("700"), 10).isEmpty());
}

void TstExchangeListings::finds_names() {
    const QVector<ExchangeListingBookPtr> books{tel_hong_kong(), tel_shanghai(), tel_istanbul()};
    const auto first = [&books](const char* text) {
        return search_listings(books, QString::fromUtf8(text), 10).value(0);
    };
    QCOMPARE(first("turk hava").listing.symbol, QStringLiteral("THYAO.IS"));
    QCOMPARE(first("türk hava yolları").listing.symbol, QStringLiteral("THYAO.IS"));
    QCOMPARE(first("garanti").match, Match::WordStart);
    for (const char* text : {"騰訊", "腾讯"}) {
        const ListingHit hit = first(text);
        QCOMPARE(hit.listing.symbol, QStringLiteral("0700.HK"));
        QCOMPARE(hit.match, Match::Start);
        QCOMPARE(hit.name(), QStringLiteral("騰訊控股"));
    }
    QCOMPARE(first("tencent").name(), QStringLiteral("TENCENT"));
    QCOMPARE(first("茅台").listing.symbol, QStringLiteral("600519.SS"));
    QCOMPARE(first("贵州茅台").match, Match::Name);
    QCOMPARE(first("貴州茅台").match, Match::Name);
    QVERIFY(search_listings(books, QStringLiteral("nothing like it"), 10).isEmpty());
}

void TstExchangeListings::best_first() {
    const QVector<ExchangeListingBookPtr> books{tel_hong_kong(), tel_istanbul()};
    // The whole name, then a part of another one.
    QCOMPARE(tel_symbols(search_listings(books, QStringLiteral("tencent"), 10)),
             (QStringList{QStringLiteral("0700.HK"), QStringLiteral("7709.HK")}));
    // Equally good: short names first, the best known before them.
    QCOMPARE(tel_symbols(search_listings(books, QStringLiteral("bankasi"), 10)),
             (QStringList{QStringLiteral("ISCTR.IS"), QStringLiteral("GARAN.IS"), QStringLiteral("YKBNK.IS")}));
    QCOMPARE(tel_symbols(search_listings(books, QStringLiteral("bankasi"), 2,
                                         {QStringLiteral("YKBNK.IS"), QStringLiteral("GARAN.IS")})),
             (QStringList{QStringLiteral("YKBNK.IS"), QStringLiteral("GARAN.IS")}));
}

QTEST_GUILESS_MAIN(TstExchangeListings)
#include "tst_exchange_listings.moc"
