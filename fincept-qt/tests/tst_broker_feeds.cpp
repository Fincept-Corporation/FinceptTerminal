// The live-price feeds: message layouts (Fyers, Zerodha, Angel One, Kotak) and BrokerWebSocketBase, the
// part every feed shares. The messages are built here byte by byte from the brokers' documents.

#include "trading/websocket/AngelFeedFrames.h"
#include "trading/websocket/BrokerWebSocketBase.h"
#include "trading/websocket/FyersFeedFrames.h"
#include "trading/websocket/FyersFeedTopic.h"
#include "trading/websocket/KiteFeedFrames.h"
#include "trading/websocket/KotakFeedFrames.h"

#include <QSignalSpy>
#include <QTest>
#include <QTimeZone>

using namespace fincept::trading;

namespace {

template <typename T>
QByteArray be(T v) {
    const T x = qToBigEndian(v);
    return QByteArray(reinterpret_cast<const char*>(&x), sizeof x);
}
template <typename T>
QByteArray le(T v) {
    const T x = qToLittleEndian(v);
    return QByteArray(reinterpret_cast<const char*>(&x), sizeof x);
}
QByteArray be32(std::initializer_list<qint32> values) {
    QByteArray out;
    for (const qint32 v : values)
        out += be(v);
    return out;
}

Instrument listing(const QString& exchange, const QString& symbol, qint64 token = 0,
                   InstrumentType type = InstrumentType::EQ) {
    Instrument i;
    i.exchange = exchange;
    i.symbol = symbol;
    i.instrument_token = token;
    i.instrument_type = type;
    return i;
}

// A feed that writes down what it is asked to request.
class FakeFeed : public BrokerWebSocketBase {
  public:
    void open() override {}
    void close() override { up = false; }
    bool is_connected() const override { return up; }
    void session(bool on) {
        up = on;
        if (on)
            resubscribe_all();
    }
    using BrokerWebSocketBase::listing;
    using BrokerWebSocketBase::merge_tick;
    using BrokerWebSocketBase::note_tick;
    using BrokerWebSocketBase::numeric_id;
    using BrokerWebSocketBase::start_health_check;
    using BrokerWebSocketBase::wants_depth;

    bool up = false;
    QStringList log;
    int stalls = 0;

  protected:
    QString feed_key(const Instrument& inst) const override {
        const QString id = numeric_id(inst);
        return id.isEmpty() ? QString() : inst.exchange + QLatin1Char('|') + id;
    }
    void send_feed_request(const QStringList& keys, bool subscribe) override {
        log.append((subscribe ? QStringLiteral("+") : QStringLiteral("-")) + keys.join(QLatin1Char(',')));
    }
    void on_depth_key_changed(const QString& from, const QString& to) override {
        log.append(QStringLiteral("book %1>%2").arg(from, to));
    }
    void on_data_stall() override {
        ++stalls;
        resubscribe_all();
    }
};

} // namespace

class TstBrokerFeeds : public QObject {
    Q_OBJECT

  private slots:
    // ── Fyers ────────────────────────────────────────────────────────────────

    void fyers_topics() {
        Instrument share = listing("NSE", "RELIANCE", 10100000002885);
        QCOMPARE(fyers_feed_topic(share), QString("sf|nse_cm|2885"));
        QCOMPARE(fyers_depth_topic("sf|nse_cm|2885"), QString("dp|nse_cm|2885"));

        Instrument option = listing("NFO", "NIFTY28MAR2422000CE", 101124032835001, InstrumentType::CE);
        QCOMPARE(fyers_feed_topic(option), QString("sf|nse_fo|35001"));

        Instrument index = listing("NSE_INDEX", "NIFTY", 101000000026000, InstrumentType::INDEX);
        index.broker_token = "Nifty 50";
        QCOMPARE(fyers_feed_topic(index), QString("if|nse_cm|Nifty 50"));
        QVERIFY(fyers_depth_topic("if|nse_cm|Nifty 50").isEmpty());
        index.broker_token.clear(); // a list stored by an older version
        index.brexchange = "NSE";
        index.brsymbol = "NIFTYBANK-INDEX";
        QCOMPARE(fyers_feed_topic(index), QString("if|nse_cm|Nifty Bank"));

        QVERIFY(fyers_feed_topic(listing("NSE", "X", 0)).isEmpty());
        QVERIFY(fyers_feed_topic(listing("??", "X", 99990000001234)).isEmpty());
    }

    void fyers_control_messages() {
        // Length, type, one field: [id][length][value]
        QCOMPARE(fyers_ack(7), QByteArray::fromHex("0009"
                                                   "03"
                                                   "01"
                                                   "01"
                                                   "0004"
                                                   "00000007"));
        const QByteArray ask = fyers_topic_request({"sf|nse_cm|2885"}, true);
        QCOMPARE(ask, QByteArray::fromHex("001a"
                                          "04"
                                          "02"
                                          "01"
                                          "0011"
                                          "0001"
                                          "0e") +
                          "sf|nse_cm|2885" +
                          QByteArray::fromHex("02"
                                              "0001"
                                              "0b"));
        QCOMPARE(fyers_topic_request({"sf|nse_cm|2885"}, false).at(2), char(5));
        QCOMPARE(fyers_full_mode().left(2), QByteArray(2, '\0'));
        QCOMPARE(fyers_fields(fyers_sign_in("key")).value(1), QByteArray("key"));
        QVERIFY(fyers_fields(QByteArray::fromHex("00ff0102010010")).isEmpty()); // cut off
    }

    void fyers_prices() {
        constexpr qint32 kNone = std::numeric_limits<qint32>::min();
        const auto snapshot = [](quint16 number, const QByteArray& topic, const QByteArray& values) {
            return QByteArray("S") + le(number) + char(topic.size()) + topic + char(values.size() / 4) + values +
                   QByteArray(2, '\0') + be<quint16>(1) + char(2) + char(3) + "NSE" + char(4) + "2885" + char(8) +
                   "RELIANCE";
        };
        const QByteArray share =
            be32({290050, 7000000, 1735000000, 1735000005, 11,     12,     290000, 290100, 5,      100,   200,
                  289000, 0,       285000,     291000,     200000, 320000, 260000, 318000, 287000, 288000});
        const QByteArray book = be32({290000, 289995, 0, 0, 0, 290100, 290105, 290110, 0, 0, //
                                      11,     21,     0, 0, 0, 12,     22,     32,     0, 0, //
                                      1,      2,      0, 0, 0, 3,      4,      5,      0, 0});
        FyersFeed feed;
        const QByteArray head = be<quint16>(0) + char(6);
        auto got = feed.apply(head + be<quint32>(41) + be<quint16>(2) + snapshot(9, "sf|nse_cm|2885", share) +
                              snapshot(10, "dp|nse_cm|2885", book));
        QVERIFY(got.complete);
        QCOMPARE(got.message_number, 41u);
        QCOMPARE(got.topics.size(), 2);

        BrokerQuote q = fyers_quote(got.topics[0]);
        QCOMPARE(q.ltp, 2900.50);
        QCOMPARE(q.close, 2880.0); // the previous session's
        QCOMPARE(q.open, 2870.0);
        QCOMPARE(q.high, 2910.0);
        QCOMPARE(q.low, 2850.0);
        QCOMPARE(q.volume, 7000000.0);
        QCOMPARE(q.bid, 2900.0);
        QCOMPARE(q.ask_size, 12.0);
        QCOMPARE(q.timestamp, 1735000000000);
        QCOMPARE(q.change, 20.5);

        const MarketDepth d = fyers_depth(got.topics[1]);
        QCOMPARE(d.bids.size(), 2);
        QCOMPARE(d.asks.size(), 3);
        QCOMPARE(d.asks[1].price, 2901.05);
        QCOMPARE(d.asks[1].quantity, 22);
        QCOMPARE(d.asks[1].orders, 4);

        // Only what changed: last price and volume. Then a last price alone.
        got = feed.apply(head + be<quint32>(42) + be<quint16>(2) + "U" + le<quint16>(9) + char(2) +
                         be32({290200, kNone}) + "L" + le<quint16>(9) + be32({290300}));
        QCOMPARE(got.topics.size(), 2);
        q = fyers_quote(got.topics[1]);
        QCOMPARE(q.ltp, 2903.0);
        QCOMPARE(q.volume, 7000000.0);
        QCOMPARE(q.close, 2880.0);

        // A number nobody gave out is skipped, not guessed; rubbish ends the message.
        QVERIFY(
            feed.apply(head + be<quint32>(43) + be<quint16>(1) + "L" + le<quint16>(77) + be32({1})).topics.isEmpty());
        QVERIFY(!feed.apply(head + be<quint32>(44) + be<quint16>(1) + "?xxxx").complete);
        QVERIFY(!feed.apply("short").complete);
        feed.clear();
        QVERIFY(
            feed.apply(head + be<quint32>(45) + be<quint16>(1) + "L" + le<quint16>(9) + be32({1})).topics.isEmpty());
    }

    // ── Zerodha ──────────────────────────────────────────────────────────────

    void kite_packets() {
        const quint32 share = 738561, currency = (5u << 8) | 3, commodity = (7u << 8) | 12;
        QByteArray full = be(share) + be32({290050, 10, 289900, 7000000, 100, 200, 287000, 291000, 285000, 288000}) +
                          be32({1735000000, 500, 600, 400, 1735000003});
        for (int i = 0; i < 10; ++i)
            full +=
                be32({10 + i, (i < 5 ? 290000 - 5 * i : 290100 + 5 * (i - 5))}) + be<quint16>(i + 1) + be<quint16>(0);
        QCOMPARE(full.size(), 184);
        const QByteArray ltp = be(currency) + be32({845000000});
        const QByteArray other = be(commodity) + be32({12345600});
        const QByteArray index =
            be<quint32>((260105u << 8) | 9) + be32({2500000, 2510000, 2490000, 2495000, 2480000, 0, 1735000009});
        const auto packet = [](const QByteArray& p) { return be<quint16>(quint16(p.size())) + p; };
        const auto ticks = kite_ticks(be<quint16>(4) + packet(full) + packet(ltp) + packet(other) + packet(index));
        QCOMPARE(ticks.size(), 4);

        QCOMPARE(ticks[0].token, share);
        QCOMPARE(ticks[0].quote.ltp, 2900.50);
        QCOMPARE(ticks[0].quote.open, 2870.0);
        QCOMPARE(ticks[0].quote.high, 2910.0);
        QCOMPARE(ticks[0].quote.low, 2850.0);
        QCOMPARE(ticks[0].quote.close, 2880.0);
        QCOMPARE(ticks[0].quote.oi, 500);
        QCOMPARE(ticks[0].quote.timestamp, 1735000000000);
        QCOMPARE(ticks[0].quote.bid, 2900.0);
        QCOMPARE(ticks[0].quote.ask, 2901.0);
        QVERIFY(ticks[0].depth.has_value());
        QCOMPARE(ticks[0].depth->bids.size(), 5);
        QCOMPARE(ticks[0].depth->asks[4].price, 2901.20);
        QCOMPARE(ticks[0].depth->asks[0].orders, 6);

        QCOMPARE(ticks[1].quote.ltp, 84.5);
        QVERIFY(!ticks[1].depth);
        QCOMPARE(ticks[2].quote.ltp, 1234.56);
        QCOMPARE(ticks[3].quote.high, 25100.0); // an index has its high before its open
        QCOMPARE(ticks[3].quote.open, 24950.0);
        QCOMPARE(ticks[3].quote.change, 200.0);

        QVERIFY(kite_ticks(QByteArray(1, '\0')).isEmpty()); // heartbeat
        QCOMPARE(kite_ticks(be<quint16>(2) + packet(ltp) + be<quint16>(184) + "cut").size(), 1);
    }

    // ── Angel One ────────────────────────────────────────────────────────────

    void angel_messages() {
        const auto message = [](char mode, char exchange, const QByteArray& token) {
            return QByteArray(1, mode) + exchange + token + QByteArray(25 - token.size(), '\0');
        };
        QByteArray snap = message(3, 2, "35001") + le<qint64>(1) + le<qint64>(1735000005000) + le<qint64>(12550);
        snap += le<qint64>(50) + le<qint64>(12000) + le<qint64>(900000) + le<double>(1) + le<double>(2);
        snap += le<qint64>(11000) + le<qint64>(13000) + le<qint64>(10500) + le<qint64>(10000);
        QCOMPARE(snap.size(), 123);
        snap += le<qint64>(1735000000) + le<qint64>(4500) + le<double>(12.5);
        for (int i = 0; i < 10; ++i) // the asks may come first
            snap += le<quint16>(i < 5 ? 0 : 1) + le<qint64>(75 * (i + 1)) +
                    le<qint64>(i < 5 ? 12555 + 5 * i : 12545 - 5 * (i - 5)) + le<quint16>(quint16(i + 1));
        snap += QByteArray(32, '\0');
        QCOMPARE(snap.size(), 379);

        const auto t = angel_tick(snap);
        QVERIFY(t.has_value());
        QCOMPARE(t->feed_key, QString("2|35001"));
        QCOMPARE(t->quote.ltp, 125.50);
        QCOMPARE(t->quote.open, 110.0);
        QCOMPARE(t->quote.high, 130.0);
        QCOMPARE(t->quote.low, 105.0);
        QCOMPARE(t->quote.close, 100.0);
        QCOMPARE(t->quote.change_pct, 25.5);
        QCOMPARE(t->quote.volume, 900000.0);
        QCOMPARE(t->quote.oi, 4500);
        QCOMPARE(t->quote.oi_change_pct, 12.5);
        QCOMPARE(t->quote.timestamp, 1735000000000);
        QCOMPARE(t->quote.bid, 125.45);
        QCOMPARE(t->quote.ask, 125.55);
        QCOMPARE(t->depth->bids.size(), 5);
        QCOMPARE(t->depth->asks[4].quantity, 375);

        const auto usd = angel_tick(message(1, 13, "1234") + le<qint64>(1) + le<qint64>(0) + le<qint64>(845000000));
        QCOMPARE(usd->quote.ltp, 84.5);
        QVERIFY(!usd->depth);
        QVERIFY(!angel_tick("pong"));
        QCOMPARE(angel_exchange_type("BFO"), 4);
        QCOMPARE(angel_exchange_type("NASDAQ"), 0);
    }

    // ── Kotak ────────────────────────────────────────────────────────────────

    void kotak_control_messages() {
        const auto json = [](const QString& text) { return QJsonDocument::fromJson(text.toUtf8()).object(); };
        const QJsonObject sign_in = json(kotak_feed_sign_in("ABC87", "SID", "TOKEN", 1735000000000));
        QCOMPARE(sign_in.value("user").toString(), QString("ABC87"));
        QCOMPARE(sign_in.value("auth").toString(), QString("SID")); // the session's id, not its token
        QCOMPARE(sign_in.value("format").toString(), QString("native_batch"));
        QCOMPARE(sign_in.value("source").toString(), QString("NEOTRADEAPI"));
        QCOMPARE(json(kotak_feed_request("subscribeScrips", {"nse_fo|44498", "nse_fo|44500"})),
                 (QJsonObject{{"event", "subscribeScrips"}, {"inputtoken", "nse_fo|44498,nse_fo|44500"}}));
        QCOMPARE(json(kotak_feed_request("subscribeIndices", {"nse_cm|Nifty 50"})),
                 (QJsonObject{{"event", "subscribeIndices"}, {"inputtoken", "nse_cm|Nifty 50"}, {"auction", false}}));
        QCOMPARE(kotak_orders_sign_in("TOKEN", "SID", false), QString("{type:cn,Authorization:TOKEN,Sid:SID,src:WEB}"));
        QCOMPARE(json(kotak_orders_sign_in("TOKEN", "SID", true)).value("Sid").toString(), QString("SID"));

        // An answer of the live server, from the tests of Kotak's client
        auto exchanges = kotak_feed_exchanges(json(
            R"({"message_code":1119,"id":"SFD_CPROD_701","version":1,"exchanges":{"nse_cm":{"value":1,"divider":100},)"
            R"("nse_fo":{"value":2,"divider":100},"cde_fo":{"value":3,"divider":10000000},)"
            R"("bse_cd":{"value":7,"divider":10000000}}})"));
        QCOMPARE(exchanges.size(), 6);
        QCOMPARE(exchanges.value(1).name, QString("nse_cm"));
        QCOMPARE(exchanges.value(3).divider, 1e7);
        QCOMPARE(exchanges.value(9).name, QString("mcx_fo")); // left out: a hundred, says the document
        QCOMPARE(exchanges.value(9).divider, 100.0);
        // Another number, and currencies whose divider is not given
        exchanges = kotak_feed_exchanges(json(R"({"exchanges":{"mcx_fo":{"value":11,"divider":100},"cde_fo":{}}})"));
        QCOMPARE(exchanges.value(11).name, QString("mcx_fo"));
        QVERIFY(!exchanges.contains(9));
        QVERIFY(!exchanges.contains(3));
    }

    void kotak_packets() {
        // The index and the quote (level 4) that the tests of Kotak's client decode
        const QByteArray index = QByteArray::fromHex(
            "5700271c01000000009065000080841e00705d1e0090ab1e0060361e0008981e00d202964900000000200b200060e316"
            "0096000000000000000000000002640000004e4946545920353000000000000000000000000000");
        const QByteArray quote = QByteArray::fromHex(
            "b000281c0104000000102d0000e803000000000000d00700000000000050c3000000000000d202964900000000d30296"
            "4900000000f049020008460200d84d020020420200224a02000a00000000000000094a02000000000001000000010000"
            "0000007b000000f40100000000000087d632416900000088840200580f0200400d0300a0860100010000000201000000"
            "6400000000000000f0490200050000006500000000000000544a020006000000");
        // The example of its document: a short quote, which is never asked for
        const QByteArray short_quote = QByteArray::fromHex("3600281c0101000700102d00008026b4680000000040e2010032000000"
                                                           "0000000090dc010077000000b0050000010000000201000000");
        const QByteArray status = QByteArray::fromHex("1000691c0100000000") + le<quint16>(1) + "OPEN" + '\0';
        QCOMPARE(index.size(), 87);
        QCOMPARE(quote.size(), 176);
        QCOMPARE(short_quote.size(), 54);
        const auto with = [](QByteArray packet, qsizetype at, const QByteArray& bytes) {
            return packet.replace(at, bytes.size(), bytes);
        };
        // The same as an order book (level 8) of two bids and an ask
        const QByteArray third = le<qint64>(102) + le<qint32>(150200) + le<qint32>(7);
        const QByteArray book = with(with(with(quote, 0, le<quint16>(192)), 5, "\x08"), 89, le<quint32>(2)) + third;
        const QByteArray no_change = with(quote, 115, le<qint32>(0));
        const QByteArray dollar = with(with(quote, 4, "\x03"), 69, le<qint32>(845000000));
        const QByteArray unknown = with(quote, 4, "\x07");

        const QHash<int, KotakFeedExchange> exchanges{{1, {"nse_cm", 100}}, {3, {"cde_fo", 1e7}}};
        const QByteArray message = short_quote + quote + status + index + unknown + book + no_change + dollar;
        const QVector<KotakTick> ticks = kotak_ticks(message, exchanges);
        QCOMPARE(ticks.size(), 5);

        QCOMPARE(ticks[0].key, QString("nse_cm|11536"));
        QCOMPARE(ticks[0].quote.ltp, 1500.50);
        QCOMPARE(ticks[0].quote.open, 1500.0);
        QCOMPARE(ticks[0].quote.high, 1510.0);
        QCOMPARE(ticks[0].quote.low, 1480.0);
        QCOMPARE(ticks[0].quote.close, 1499.45); // what the change of 1.05 is since
        QCOMPARE(ticks[0].quote.change, 1.05);
        QCOMPARE(ticks[0].quote.volume, 50000.0);
        QCOMPARE(ticks[0].quote.oi, 500);
        QCOMPARE(ticks[0].quote.timestamp, 1234567890);
        QCOMPARE(ticks[0].quote.bid, 1500.0);
        QCOMPARE(ticks[0].quote.bid_size, 100.0);
        QCOMPARE(ticks[0].quote.ask, 1501.0);
        QCOMPARE(ticks[0].quote.ask_size, 101.0);
        QVERIFY(!ticks[0].depth);

        QCOMPARE(ticks[1].key, QString("nse_cm|NIFTY 50"));
        QCOMPARE(ticks[1].quote.ltp, 20050.0);
        QCOMPARE(ticks[1].quote.open, 20000.0);
        QCOMPARE(ticks[1].quote.high, 20100.0);
        QCOMPARE(ticks[1].quote.low, 19800.0);
        QCOMPARE(ticks[1].quote.close, 19900.0);
        QCOMPARE(ticks[1].quote.change, 150.0);

        QVERIFY(ticks[2].depth.has_value());
        QCOMPARE(ticks[2].depth->bids.size(), 2);
        QCOMPARE(ticks[2].depth->bids[1].price, 1501.0);
        QCOMPARE(ticks[2].depth->bids[1].orders, 6);
        QCOMPARE(ticks[2].depth->asks.size(), 1);
        QCOMPARE(ticks[2].depth->asks[0].price, 1502.0);
        QCOMPARE(ticks[2].depth->asks[0].quantity, 102);
        QCOMPARE(ticks[2].depth->ltp, 1500.5);

        QCOMPARE(ticks[3].quote.close, 1490.0);
        QCOMPARE(ticks[4].key, QString("cde_fo|11536"));
        QCOMPARE(ticks[4].quote.ltp, 84.5);

        QCOMPARE(kotak_ticks(message.chopped(1), exchanges).size(), 4); // the last one is cut off
        QCOMPARE(kotak_ticks(with(quote, 0, le<quint16>(160)).left(160), exchanges).size(), 1); // so is its ask
        QVERIFY(kotak_ticks(with(quote, 0, le<quint16>(100)).left(100), exchanges).isEmpty());
        QVERIFY(kotak_ticks(message, {}).isEmpty()); // not signed in
        QVERIFY(kotak_ticks(QByteArray(64, '\0'), exchanges).isEmpty());
    }

    void kotak_times() {
        const qint64 now = 1798086600; // 24 December 2026
        QCOMPARE(kotak_tick_time(now - 5, now), now - 5);
        QCOMPARE(kotak_tick_time(now - 5 - 315513000, now), now - 5); // counted from 1980
        QCOMPARE(kotak_tick_time(0, now), 0);
        QCOMPARE(kotak_tick_time(-2209008600, now), 0); // 1900: there has been none
        QCOMPARE(kotak_tick_time(now + 19800, now), 0);
    }

    // ── What every feed shares ───────────────────────────────────────────────

    void only_changes_go_over_the_wire() {
        FakeFeed feed;
        feed.set_instruments({listing("NSE", "RELIANCE", 2885), listing("NSE", "TCS", 11536)});
        QTest::qWait(200);
        QVERIFY(feed.log.isEmpty()); // no session yet
        feed.session(true);
        QCOMPARE(feed.log, QStringList{"+NSE|11536,NSE|2885"});

        feed.log.clear();
        // One leaves, one stays, two come — BSE numbers the same share differently — in one go.
        feed.set_instruments({listing("NSE", "TCS", 11536)});
        feed.set_instruments(
            {listing("NSE", "TCS", 11536), listing("BSE", "RELIANCE", 500325), listing("NFO", "X", 2885)});
        QTRY_COMPARE(feed.log.size(), 2);
        QCOMPARE(feed.log, QStringList({"-NSE|2885", "+BSE|500325,NFO|2885"}));

        feed.log.clear();
        feed.session(false);
        feed.session(true); // a new session knows nothing
        QCOMPARE(feed.log, QStringList{"+BSE|500325,NFO|2885,NSE|11536"});
        QCOMPARE(feed.instrument_count(), 3);
    }

    void a_tick_is_named_after_the_listing_asked_for() {
        FakeFeed feed;
        feed.set_instruments({listing("NSE", "RELIANCE", 2885), listing("NFO", "NIFTY28MAR2422000CE", 2885)});
        QCOMPARE(feed.listing("NSE|2885")->symbol, QString("RELIANCE"));
        QCOMPARE(feed.listing("NFO|2885")->exchange, QString("NFO"));
        QVERIFY(!feed.listing("BSE|2885"));
        // A listing without a number of the broker's carries a hash, which means nothing to it.
        QVERIFY(FakeFeed::numeric_id(listing("NSE_INDEX", "NIFTY", (1LL << 53) + 5)).isEmpty());
    }

    void the_book_follows_the_screen() {
        FakeFeed feed;
        feed.set_instruments({listing("NSE", "TCS", 11536), listing("NSE", "RELIANCE", 2885)});
        feed.set_depth_instrument(listing("NSE", "TCS", 11536));
        feed.set_depth_instrument(listing("NSE", "TCS", 11536)); // no news
        QVERIFY(feed.wants_depth("NSE|11536"));
        feed.set_depth_instrument(listing("NSE", "RELIANCE", 2885));
        feed.set_depth_instrument(std::nullopt);
        QVERIFY(!feed.wants_depth(""));
        QCOMPARE(feed.log, QStringList({"book >NSE|11536", "book NSE|11536>NSE|2885", "book NSE|2885>"}));
    }

    void partial_ticks_keep_the_rest() {
        FakeFeed feed;
        BrokerQuote first;
        first.ltp = 100;
        first.close = 98;
        first.bid = 99.9;
        feed.merge_tick("k", first);
        BrokerQuote change;
        change.ltp = 101;
        const BrokerQuote now = feed.merge_tick("k", change);
        QCOMPARE(now.ltp, 101.0);
        QCOMPARE(now.close, 98.0);
        QCOMPARE(now.bid, 99.9);
        QCOMPARE(feed.merge_tick("another", change).close, 0.0);
    }

    void silence_in_an_open_market_reconnects() {
        FakeFeed feed;
        feed.set_instruments({listing("NOWHERE", "X", 1)}); // an exchange without known hours counts as open
        feed.session(true);
        QSignalSpy errors(&feed, &BrokerWebSocketBase::error_occurred);
        feed.start_health_check(20, 100);
        feed.note_tick();
        QTRY_COMPARE_WITH_TIMEOUT(feed.stalls, 1, 2000);
        QCOMPARE(errors.size(), 1);
        QTest::qWait(120); // the wait doubles, so nothing more yet …
        QCOMPARE(feed.stalls, 1);
        QTRY_COMPARE_WITH_TIMEOUT(feed.stalls, 2, 2000); // … but in the end
    }

    void exchange_hours() {
        const auto utc = [](int day, int h, int m) {
            return QDateTime(QDate(2026, 12, day), QTime(h, m), QTimeZone::UTC);
        };
        // Monday 28 December 2026
        QVERIFY(broker_feed_market_open("NFO", utc(28, 6, 0)));   // 11:30 IST
        QVERIFY(!broker_feed_market_open("NFO", utc(28, 11, 0))); // 16:30 IST
        QVERIFY(broker_feed_market_open("MCX", utc(28, 17, 0)));  // 22:30 IST
        QVERIFY(!broker_feed_market_open("CDS", utc(28, 12, 0))); // 17:30 IST
        QVERIFY(!broker_feed_market_open("MCX", utc(27, 6, 0)));  // a Sunday
        QVERIFY(broker_feed_market_open("SOMEWHERE", utc(27, 6, 0)));

        QVERIFY(!broker_feed_market_open("US", utc(28, 13, 0))); // 08:00 in New York
        QVERIFY(broker_prices_move("US", utc(28, 13, 0)));       // … before the open they trade already
        QVERIFY(!broker_prices_move("US", utc(28, 7, 0)));
        QVERIFY(!broker_prices_move("US", utc(25, 15, 0))); // Christmas

        QCOMPARE(broker_day_start("NFO", utc(28, 20, 0)), utc(28, 18, 30)); // already the 29th in India
        QCOMPARE(broker_day_start("MCX", utc(28, 6, 0)), utc(27, 18, 30));
        QCOMPARE(broker_day_start("US", utc(28, 3, 0)), utc(27, 5, 0));
    }
};

QTEST_GUILESS_MAIN(TstBrokerFeeds)
#include "tst_broker_feeds.moc"
