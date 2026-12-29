// Unit tests for src/services/connectors/ConnectorCatalog: a connector with worldwide data opens on
// the user's own country and one of its shares, the US and US-only sources keep what the catalogue
// says. Over the shipped resources/data_connectors.json.

#include "services/connectors/ConnectorCatalog.h"
#include "storage/secure/SecureStorage.h"

#include <QJsonObject>
#include <QTest>

using namespace fincept::services::connectors;

namespace fincept {
// The catalogue asks for keys only when a connector runs, which nothing here does.
std::unique_ptr<ISecretBackend> make_default_secret_backend() {
    return nullptr;
}
} // namespace fincept

class TstConnectorHome : public QObject {
    Q_OBJECT
  private slots:
    void initTestCase();
    void us_keeps_the_catalogue();
    void indonesia();
    void countries_a_source_lacks();
    void us_sources_stay();

  private:
    static const ConnectorInfo* find(const char* name);
    static QString default_of(const char* connector, const char* param);
    static void use(const char* country, const char* iso3, const char* name, const char* symbol);
};

const ConnectorInfo* TstConnectorHome::find(const char* name) {
    for (const ConnectorInfo& c : ConnectorCatalog::instance().connectors())
        if (c.name == QLatin1String(name))
            return &c;
    return nullptr;
}

/// Default of the first parameter called `param` in any command.
QString TstConnectorHome::default_of(const char* connector, const char* param) {
    const ConnectorInfo* c = find(connector);
    if (!c)
        return QStringLiteral("no such connector");
    for (const ConnectorCommand& command : c->commands)
        for (const QJsonValue& p : command.params_json)
            if (p.toObject().value("name").toString() == QLatin1String(param))
                return p.toObject().value("default").toString();
    return QStringLiteral("no such parameter");
}

void TstConnectorHome::use(const char* country, const char* iso3, const char* name, const char* symbol) {
    ConnectorCatalog::instance().set_home({QString::fromLatin1(country), QString::fromLatin1(iso3),
                                           QString::fromLatin1(name), QString::fromLatin1(symbol)});
    QVERIFY(ConnectorCatalog::instance().reload());
}

void TstConnectorHome::initTestCase() {
    QVERIFY2(ConnectorCatalog::instance().ensure_loaded(), qPrintable(ConnectorCatalog::instance().load_error()));
}

void TstConnectorHome::us_keeps_the_catalogue() {
    const auto before = ConnectorCatalog::instance().connectors();
    use("US", "USA", "United States", "AAPL");
    const auto& after = ConnectorCatalog::instance().connectors();
    QCOMPARE(after.size(), before.size());
    for (int i = 0; i < after.size(); ++i) {
        QCOMPARE(after[i].default_args, before[i].default_args);
        QCOMPARE(after[i].sample_args, before[i].sample_args);
        for (int k = 0; k < after[i].commands.size(); ++k)
            QCOMPARE(after[i].commands[k].params_json, before[i].commands[k].params_json);
    }
}

void TstConnectorHome::indonesia() {
    use("ID", "IDN", "Indonesia", "BBCA.JK");
    QCOMPARE(find("data_imf")->sample_args, QStringList{QStringLiteral("IDN")});
    QCOMPARE(find("data_imf")->default_args, QStringList{QStringLiteral("IDN")});
    QCOMPARE(find("data_yfinance")->sample_args, QStringList{QStringLiteral("BBCA.JK")});
    QCOMPARE(find("data_bis")->sample_args.value(1), QStringLiteral("ID"));
    QCOMPARE(default_of("data_world_bank_extra", "country"), QStringLiteral("ID"));
    QCOMPARE(default_of("data_maddison_project", "country"), QStringLiteral("IDN"));
    QCOMPARE(default_of("data_owid_co2", "country"), QStringLiteral("Indonesia"));
    QCOMPARE(default_of("data_worldbank", "countries"), QStringLiteral("IDN,USA,CHN,IND"));
    use("IN", "IND", "India", "RELIANCE.NS");
    QCOMPARE(default_of("data_worldbank", "countries"), QStringLiteral("IND,USA,CHN"));
}

void TstConnectorHome::countries_a_source_lacks() {
    use("DE", "DEU", "Germany", "SAP.DE"); // the policy rate is the euro area's
    QCOMPARE(find("data_bis")->sample_args.value(1), QStringLiteral("XM"));
    QCOMPARE(find("data_oecd_health")->sample_args, QStringList{QStringLiteral("DEU")});
    use("VN", "VNM", "Vietnam", "FPT.VN"); // neither with the OECD nor with the BIS
    QCOMPARE(find("data_bis")->sample_args.value(1), QStringLiteral("US"));
    QCOMPARE(find("data_oecd_health")->sample_args, QStringList{QStringLiteral("USA")});
    use("TW", "TWN", "Taiwan", "2330.TW");
    QCOMPARE(default_of("data_world_bank_extra", "country"), QStringLiteral("US"));
    QCOMPARE(find("data_imf")->sample_args, QStringList{QStringLiteral("TWN")});
}

void TstConnectorHome::us_sources_stay() {
    use("BR", "BRA", "Brazil", "PETR4.SA");
    QCOMPARE(find("data_sec")->sample_args, QStringList{QStringLiteral("AAPL")});
    QCOMPARE(find("data_alphavantage")->default_args, QStringList{QStringLiteral("AAPL")});
}

QTEST_GUILESS_MAIN(TstConnectorHome)
#include "tst_connector_home.moc"
